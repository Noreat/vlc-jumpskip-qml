/*****************************************************************************
 * jumpskipmodel.cpp : JumpSkip data model for the VLC 4 QML interface
 *****************************************************************************
 * Copyright (C) 2026 the vlc-jumpskip-qml authors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include "jumpskipmodel.hpp"

#include <QAtomicInt>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QMutexLocker>
#include <QTextStream>
#include <QThread>

#include <algorithm>
#include <climits>
#include <cstring>

extern "C" {
#include "jumpskip/cache.h"
#include "jumpskip/config.h"
#include "jumpskip/media.h"
#include "jumpskip/providers.h"
#include "jumpskip/resolve.h"
#include "jumpskip/segment.h"
#include "jumpskip/util.h"
}

namespace {

QMutex &apiMutex()
{
    static QMutex mutex;
    return mutex;
}

QString configPath()
{
    QString base = QString::fromLocal8Bit( qgetenv( "XDG_CONFIG_HOME" ) );
    if ( base.isEmpty() )
        base = QDir::homePath() + QStringLiteral( "/.config" );
    return base + QStringLiteral( "/vlc-jumpskip/config.ini" );
}

using IniSection = QMap<QString, QString>;
using IniFile = QMap<QString, IniSection>;

IniFile readIni()
{
    IniFile ini;
    QFile file( configPath() );
    if ( !file.open( QIODevice::ReadOnly | QIODevice::Text ) )
        return ini;

    QString section;
    QTextStream stream( &file );
    while ( !stream.atEnd() ) {
        QString line = stream.readLine().trimmed();
        if ( line.isEmpty() || line.startsWith( QLatin1Char( '#' ) ) ||
             line.startsWith( QLatin1Char( ';' ) ) )
            continue;
        if ( line.startsWith( QLatin1Char( '[' ) ) && line.endsWith( QLatin1Char( ']' ) ) ) {
            section = line.mid( 1, line.size() - 2 ).trimmed();
            continue;
        }
        int equals = line.indexOf( QLatin1Char( '=' ) );
        if ( equals < 0 || section.isEmpty() )
            continue;
        ini[section][line.left( equals ).trimmed()] = line.mid( equals + 1 ).trimmed();
    }
    return ini;
}

bool writeIni( const IniFile &ini )
{
    QString path = configPath();
    QDir().mkpath( QFileInfo( path ).absolutePath() );
    QFile file( path );
    if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text ) )
        return false;

    QTextStream stream( &file );
    stream << "# JumpSkip configuration (edited in VLC)\n";
    for ( auto section = ini.constBegin(); section != ini.constEnd(); ++section ) {
        stream << "\n[" << section.key() << "]\n";
        for ( auto entry = section.value().constBegin(); entry != section.value().constEnd(); ++entry )
            stream << entry.key() << '=' << entry.value() << '\n';
    }
    stream.flush();
    return stream.status() == QTextStream::Ok;
}

QVariantList normalizedSegments( const js_segment *segments, size_t count, double length )
{
    QVariantList list;
    if ( length <= 0.0 )
        return list;
    for ( size_t i = 0; i < count && list.size() < 128; ++i ) {
        const js_segment &segment = segments[i];
        if ( segment.end <= segment.start )
            continue;
        QVariantMap entry;
        entry.insert( QStringLiteral( "kind" ), QString::fromUtf8( js_segment_kind_name( segment.kind ) ) );
        entry.insert( QStringLiteral( "startPosition" ),
                      qBound( 0.0, segment.start / length, 1.0 ) );
        entry.insert( QStringLiteral( "endPosition" ),
                      qBound( 0.0, segment.end / length, 1.0 ) );
        list.append( entry );
    }
    return list;
}

QStringList typeListFromString( const QString &value )
{
    QStringList types;
    for ( const QString &token : value.split( QLatin1Char( ',' ) ) ) {
        QString type = token.trimmed().toLower();
        type.replace( QLatin1Char( '-' ), QLatin1Char( '_' ) );
        if ( type == QLatin1String( "intro" ) || type == QLatin1String( "recap" ) ||
             type == QLatin1String( "outro" ) || type == QLatin1String( "preview" ) ||
             type == QLatin1String( "post_credits" ) )
            types << type;
    }
    return types;
}

} /* namespace */


static QString jsxCachePath( const char *name )
{
    char *dir = js_default_cache_dir();
    QString path;
    if ( dir != NULL ) {
        path = QString::fromUtf8( dir ) + QLatin1Char( '/' ) + QLatin1String( name );
        free( dir );
    }
    return path;
}

static QJsonArray jsxReadArray( const QString &path )
{
    QFile file( path );
    if ( !file.open( QIODevice::ReadOnly ) )
        return QJsonArray();
    QJsonDocument doc = QJsonDocument::fromJson( file.readAll() );
    return doc.isArray() ? doc.array() : QJsonArray();
}

static bool jsxWriteArray( const QString &path, const QJsonArray &array )
{
    if ( path.isEmpty() )
        return false;
    QDir().mkpath( QFileInfo( path ).absolutePath() );
    QFile file( path );
    if ( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
        return false;
    return file.write( QJsonDocument( array ).toJson( QJsonDocument::Compact ) ) >= 0;
}

static QJsonObject jsxReadOverrides()
{
    QFile file( jsxCachePath( "media-overrides.json" ) );
    if ( !file.open( QIODevice::ReadOnly ) )
        return QJsonObject();
    QJsonDocument doc = QJsonDocument::fromJson( file.readAll() );
    return doc.isObject() ? doc.object() : QJsonObject();
}

static void jsxApplyOverride( js_media &media, const QString &uri )
{
    QJsonObject entry = jsxReadOverrides().value( uri ).toObject();
    if ( entry.isEmpty() )
        return;
    if ( entry.contains( QStringLiteral( "title" ) ) ) {
        free( media.title );
        media.title = js_strdup( entry.value( QStringLiteral( "title" ) ).toString().toUtf8().constData() );
    }
    if ( entry.contains( QStringLiteral( "imdb" ) ) ) {
        free( media.imdb );
        media.imdb = js_strdup( entry.value( QStringLiteral( "imdb" ) ).toString().toUtf8().constData() );
    }
    if ( entry.contains( QStringLiteral( "year" ) ) )
        media.year = entry.value( QStringLiteral( "year" ) ).toInt();
    if ( entry.contains( QStringLiteral( "season" ) ) ) {
        media.season = entry.value( QStringLiteral( "season" ) ).toInt();
        if ( media.season > 0 ) media.is_tv = true;
    }
    if ( entry.contains( QStringLiteral( "episode" ) ) ) {
        media.episode = entry.value( QStringLiteral( "episode" ) ).toInt();
        if ( media.episode > 0 ) media.is_tv = true;
    }
}

static QVariantList jsxPendingForUri( const QString &uri, double length )
{
    QVariantList list;
    QJsonArray array = jsxReadArray( jsxCachePath( "pending.json" ) );
    for ( int i = 0; i < array.size(); ++i ) {
        QJsonObject obj = array.at( i ).toObject();
        if ( obj.value( QStringLiteral( "uri" ) ).toString() != uri )
            continue;
        double start = obj.value( QStringLiteral( "start" ) ).toDouble();
        double end = obj.value( QStringLiteral( "end" ) ).toDouble();
        if ( length > 0.0 ) {
            if ( end > length ) end = length;
            if ( start > length ) continue;
        }
        QVariantMap entry;
        entry.insert( QStringLiteral( "kind" ),
            QString::fromUtf8( js_segment_kind_name( (js_segment_kind)obj.value( QStringLiteral( "kind" ) ).toInt() ) ) );
        double total = length > 0.0 ? length : ( end > 0.0 ? end : 1.0 );
        entry.insert( QStringLiteral( "startPosition" ), qBound( 0.0, start / total, 1.0 ) );
        entry.insert( QStringLiteral( "endPosition" ), qBound( 0.0, end / total, 1.0 ) );
        list.append( entry );
    }
    return list;
}

static QVariantList jsxSuggestions( js_cache *cache, js_media &media,
                                    const js_config &config, double length,
                                    double duration )
{
    QVariantList list;
    if ( cache == nullptr || !media.is_tv || media.episode <= 1 )
        return list;
    if ( ( media.imdb == NULL || media.imdb[0] == '\0' ) && media.tmdb <= 0 && media.tvdb <= 0 ) {
        js_resolve_config resolver;
        js_resolve_config_init( &resolver );
        resolver.tmdb_key = config.providers.tmdb_key;
        resolver.timeout_sec = config.providers.timeout_sec;
        js_resolve_media( &media, &resolver );
    }
    js_media previous = media;
    previous.episode = media.episode - 1;
    js_entry entry;
    js_entry_init( &entry );
    int hit = js_cache_lookup( cache, &previous, js_now_sec(), &entry );
    if ( hit == 0 && media.title != NULL && media.title[0] != '\0' ) {
        js_media weak;
        js_media_init( &weak );
        weak.title = js_strdup( media.title );
        weak.year = media.year;
        weak.is_tv = true;
        weak.season = media.season;
        weak.episode = media.episode - 1;
        hit = js_cache_lookup( cache, &weak, js_now_sec(), &entry );
        js_media_free( &weak );
    }
    if ( hit != 0 ) {
        double previousLength = entry.media.duration > 0.0 ? entry.media.duration
                                                           : ( duration > 0.0 ? duration : 0.0 );
        if ( previousLength <= 0.0 && entry.segment_count > 0 )
            previousLength = entry.segments[entry.segment_count - 1].end;
        double total = duration > 0.0 ? duration : previousLength;
        if ( previousLength > 0.0 && total > 0.0 ) {
            for ( size_t i = 0; i < entry.segment_count; ++i ) {
                const js_segment &source = entry.segments[i];
                if ( !( source.end > source.start ) )
                    continue;
                double startPos = source.start / previousLength;
                double endPos = source.end / previousLength;
                if ( ( source.kind == JS_SEG_OUTRO || source.kind == JS_SEG_PREVIEW ) && endPos > 0.97 )
                    endPos = 1.0;
                QVariantMap item;
                item.insert( QStringLiteral( "kind" ),
                    QString::fromUtf8( js_segment_kind_name( source.kind ) ) );
                item.insert( QStringLiteral( "startPosition" ), qBound( 0.0, startPos, 1.0 ) );
                item.insert( QStringLiteral( "endPosition" ), qBound( 0.0, endPos, 1.0 ) );
                list.append( item );
            }
        }
    }
    js_entry_free( &entry );
    return list;
}

JumpskipModel::JumpskipModel( QObject *parent )
    : QObject( parent ), m_autoSkip( false ), m_generation( 0 )
{
    const IniFile ini = readIni();
    const IniSection skip = ini.value( QStringLiteral( "skip" ) );
    m_skipTypes = typeListFromString( skip.value( QStringLiteral( "types" ),
                                                   QStringLiteral( "intro,recap,outro" ) ) );
    const QString autoValue = skip.value( QStringLiteral( "auto_skip" ) ).toLower();
    m_autoSkip = ( autoValue == QLatin1String( "yes" ) || autoValue == QLatin1String( "true" ) ||
                   autoValue == QLatin1String( "1" ) );
}

void JumpskipModel::applySkipSettings( bool autoSkip, const QStringList &types )
{
    if ( m_autoSkip == autoSkip && m_skipTypes == types )
        return;
    m_autoSkip = autoSkip;
    m_skipTypes = types;
    persistSkip();
    emit autoSkipChanged();
    emit skipTypesChanged();
}

void JumpskipModel::setAutoSkip( bool value )
{
    applySkipSettings( value, m_skipTypes );
}

void JumpskipModel::setSkipTypes( const QStringList &types )
{
    applySkipSettings( m_autoSkip, types );
}

void JumpskipModel::persistSkip()
{
    IniFile ini = readIni();
    IniSection &skip = ini[QStringLiteral( "skip" )];
    skip[QStringLiteral( "auto_skip" )] = m_autoSkip ? QStringLiteral( "yes" )
                                                    : QStringLiteral( "no" );
    skip[QStringLiteral( "types" )] = m_skipTypes.join( QLatin1Char( ',' ) );
    writeIni( ini );
}

QVariantMap JumpskipModel::settings() const
{
    const IniFile ini = readIni();
    const IniSection providers = ini.value( QStringLiteral( "providers" ) );
    const IniSection cache = ini.value( QStringLiteral( "cache" ) );
    const IniSection skip = ini.value( QStringLiteral( "skip" ) );

    QVariantMap values;
    values.insert( QStringLiteral( "introdb_key" ), providers.value( QStringLiteral( "introdb_key" ) ) );
    values.insert( QStringLiteral( "theintrodb_key" ), providers.value( QStringLiteral( "theintrodb_key" ) ) );
    values.insert( QStringLiteral( "skipdb_key" ), providers.value( QStringLiteral( "skipdb_key" ) ) );
    values.insert( QStringLiteral( "tmdb_key" ), providers.value( QStringLiteral( "tmdb_key" ) ) );
    values.insert( QStringLiteral( "priority_tv" ),
                   providers.value( QStringLiteral( "priority_tv" ),
                                    QStringLiteral( "introdb,theintrodb,skipdb" ) ) );
    values.insert( QStringLiteral( "priority_movie" ),
                   providers.value( QStringLiteral( "priority_movie" ),
                                    QStringLiteral( "introdb,theintrodb,skipdb" ) ) );
    values.insert( QStringLiteral( "priority_anime" ),
                   providers.value( QStringLiteral( "priority_anime" ),
                                    QStringLiteral( "aniskip,introdb,theintrodb,skipdb" ) ) );
    values.insert( QStringLiteral( "timeout_sec" ),
                   providers.value( QStringLiteral( "timeout_sec" ), QStringLiteral( "8" ) ).toInt() );
    values.insert( QStringLiteral( "ttl_days" ),
                   cache.value( QStringLiteral( "ttl_days" ), QStringLiteral( "30" ) ).toInt() );
    values.insert( QStringLiteral( "empty_ttl_days" ),
                   cache.value( QStringLiteral( "empty_ttl_days" ), QStringLiteral( "3" ) ).toInt() );
    values.insert( QStringLiteral( "cache_dir" ), cache.value( QStringLiteral( "dir" ) ) );
    values.insert( QStringLiteral( "auto_skip" ), m_autoSkip );
    values.insert( QStringLiteral( "types" ), m_skipTypes.join( QLatin1Char( ',' ) ) );
    return values;
}

bool JumpskipModel::saveSettings( const QVariantMap &values )
{
    IniFile ini = readIni();
    IniSection &providers = ini[QStringLiteral( "providers" )];
    IniSection &cache = ini[QStringLiteral( "cache" )];
    IniSection &skip = ini[QStringLiteral( "skip" )];

    const auto put = []( IniSection &section, const QString &key, const QVariantMap &map ) {
        if ( map.contains( key ) )
            section[key] = map.value( key ).toString();
    };
    put( providers, QStringLiteral( "introdb_key" ), values );
    put( providers, QStringLiteral( "theintrodb_key" ), values );
    put( providers, QStringLiteral( "skipdb_key" ), values );
    put( providers, QStringLiteral( "tmdb_key" ), values );
    put( providers, QStringLiteral( "priority_tv" ), values );
    put( providers, QStringLiteral( "priority_movie" ), values );
    put( providers, QStringLiteral( "priority_anime" ), values );
    if ( values.contains( QStringLiteral( "timeout_sec" ) ) )
        providers[QStringLiteral( "timeout_sec" )] = values.value( QStringLiteral( "timeout_sec" ) ).toString();
    if ( values.contains( QStringLiteral( "ttl_days" ) ) )
        cache[QStringLiteral( "ttl_days" )] = values.value( QStringLiteral( "ttl_days" ) ).toString();
    if ( values.contains( QStringLiteral( "empty_ttl_days" ) ) )
        cache[QStringLiteral( "empty_ttl_days" )] = values.value( QStringLiteral( "empty_ttl_days" ) ).toString();
    put( cache, QStringLiteral( "dir" ), values );

    if ( values.contains( QStringLiteral( "auto_skip" ) ) )
        skip[QStringLiteral( "auto_skip" )] = values.value( QStringLiteral( "auto_skip" ) ).toBool()
                                              ? QStringLiteral( "yes" ) : QStringLiteral( "no" );
    if ( values.contains( QStringLiteral( "types" ) ) )
        skip[QStringLiteral( "types" )] = values.value( QStringLiteral( "types" ) ).toString();
    skip[QStringLiteral( "epsilon" )] = QStringLiteral( "1.0" );

    if ( !writeIni( ini ) )
        return false;

    if ( values.contains( QStringLiteral( "auto_skip" ) ) )
        m_autoSkip = values.value( QStringLiteral( "auto_skip" ) ).toBool();
    if ( values.contains( QStringLiteral( "types" ) ) )
        m_skipTypes = typeListFromString( values.value( QStringLiteral( "types" ) ).toString() );
    emit autoSkipChanged();
    emit skipTypesChanged();
    return true;
}

void JumpskipModel::load( const QUrl &url, int lengthSeconds )
{
    const int generation = m_generation.fetchAndAddOrdered( 1 ) + 1;
    const QString location = url.isLocalFile() ? url.toLocalFile() : url.toString();
    if ( location.isEmpty() ) {
        m_segments.clear();
        emit segmentsChanged();
        return;
    }
    const QByteArray local = location.toUtf8();

    QThread *thread = QThread::create( [this, generation, local, lengthSeconds]() {
        QMutexLocker<QMutex> locker( &apiMutex() );

        js_config config;
        js_config_init( &config );
        QByteArray configName = configPath().toUtf8();
        js_config_load( &config, configName.constData() );

        js_media media;
        js_media_init( &media );
        QVariantList result;
        QVariantList resultSuggestions;
        QVariantList resultPending;
        js_identify_path( local.constData(), nullptr, &media );
        jsxApplyOverride( media, QString::fromUtf8( local ) );
        if ( media.title || media.imdb ) {
            media.duration = lengthSeconds > 0 ? lengthSeconds : 0.0;

            char *cacheDir = nullptr;
            if ( config.cache_dir && *config.cache_dir ) {
                cacheDir = ( config.cache_dir[0] == '~' )
                               ? js_expand_home( config.cache_dir )
                               : js_strdup( config.cache_dir );
            } else {
                cacheDir = js_default_cache_dir();
            }

            js_cache *cache = cacheDir ? js_cache_open( cacheDir ) : nullptr;
            js_segment *segments = nullptr;
            size_t segmentCount = 0;
            double length = media.duration;

            if ( cache ) {
                js_entry entry;
                js_entry_init( &entry );
                if ( js_cache_lookup( cache, &media, js_now_sec(), &entry ) != 0 ) {
                    segments = entry.segments;
                    segmentCount = entry.segment_count;
                    entry.segments = nullptr;
                    entry.segment_count = 0;
                    if ( length <= 0.0 )
                        length = entry.media.duration;
                }
                js_entry_free( &entry );

                if ( segmentCount == 0 ) {
                    js_resolve_config resolver;
                    js_resolve_config_init( &resolver );
                    resolver.tmdb_key = config.providers.tmdb_key;
                    resolver.timeout_sec = config.providers.timeout_sec;
                    js_resolve_media( &media, &resolver );

                    js_provider_list providers;
                    if ( js_provider_list_for_media( &config.providers, &media, &providers ) == 0 ) {
                        js_segment *merged = nullptr;
                        size_t mergedCount = 0;
                        for ( size_t i = 0; i < providers.count; ++i ) {
                            js_provider_result provider;
                            memset( &provider, 0, sizeof provider );
                            if ( js_providers_query( &media, providers.names[i],
                                                     &config.providers, &provider ) != 0 ) {
                                free( provider.segments );
                                continue;
                            }
                            if ( provider.segment_count > 0 ) {
                                js_segment *grown = static_cast<js_segment *>(
                                    realloc( merged, ( mergedCount + provider.segment_count ) *
                                                     sizeof( js_segment ) ) );
                                if ( grown ) {
                                    merged = grown;
                                    memcpy( merged + mergedCount, provider.segments,
                                            provider.segment_count * sizeof( js_segment ) );
                                    mergedCount += provider.segment_count;
                                }
                            }
                            free( provider.segments );
                        }
                        js_provider_list_free( &providers );
                        if ( mergedCount > 0 ) {
                            js_segments_sort( merged, mergedCount );
                            js_entry fresh;
                            js_entry_init( &fresh );
                            fresh.key = js_media_key( &media );
                            fresh.media.title = media.title ? js_strdup( media.title ) : nullptr;
                            fresh.media.imdb = media.imdb ? js_strdup( media.imdb ) : nullptr;
                            fresh.media.year = media.year;
                            fresh.media.season = media.season;
                            fresh.media.episode = media.episode;
                            fresh.media.tmdb = media.tmdb;
                            fresh.media.tvdb = media.tvdb;
                            fresh.media.mal = media.mal;
                            fresh.media.is_tv = media.is_tv;
                            fresh.media.duration = media.duration;
                            fresh.segments = merged;
                            fresh.segment_count = mergedCount;
                            fresh.fetched_at = js_now_sec();
                            int days = config.ttl_days > 0 ? config.ttl_days : 0;
                            fresh.expires_at = days > 0 ? fresh.fetched_at + (int64_t)days * 86400
                                                        : INT64_MAX;
                            js_cache_store( cache, &fresh );
                            js_entry_free( &fresh );
                            merged = nullptr;
                            mergedCount = 0;

                            js_entry reloaded;
                            js_entry_init( &reloaded );
                            if ( js_cache_lookup( cache, &media, js_now_sec(), &reloaded ) != 0 ) {
                                segments = reloaded.segments;
                                segmentCount = reloaded.segment_count;
                                reloaded.segments = nullptr;
                                reloaded.segment_count = 0;
                                if ( length <= 0.0 )
                                    length = reloaded.media.duration;
                            }
                            js_entry_free( &reloaded );
                        }
                        free( merged );
                    }
                }
            }
            free( cacheDir );

            if ( length <= 0.0 )
                length = media.duration;
            if ( length <= 0.0 && segmentCount > 0 )
                length = segments[segmentCount - 1].end;

            result = normalizedSegments( segments, segmentCount, length );
            QVariantList suggestionsList;
            if ( result.isEmpty() )
                suggestionsList = jsxSuggestions( cache, media, config, length,
                                                  lengthSeconds > 0 ? lengthSeconds : 0.0 );
            free( segments );
            resultPending = jsxPendingForUri( QString::fromUtf8( local ), length );
            resultSuggestions = suggestionsList;
            if ( cache != nullptr )
                js_cache_close( cache );
        }
        js_media_free( &media );
        js_config_free( &config );

        QMetaObject::invokeMethod( this, [this, generation, result, resultSuggestions, resultPending]() {
            if ( generation != m_generation.loadAcquire() )
                return;
            m_segments = result;
            m_suggestions = resultSuggestions;
            m_pending = resultPending;
            emit segmentsChanged();
            emit suggestionsChanged();
            emit pendingChanged();
        }, Qt::QueuedConnection );
    } );
    connect( thread, &QThread::finished, thread, &QObject::deleteLater );
    thread->start();
}


void JumpskipModel::submit( const QUrl &url, int kind, double start, double end,
                            int lengthSeconds )
{
    const QString location = url.isLocalFile() ? url.toLocalFile() : url.toString();
    QByteArray configName = configPath().toUtf8();
    QString resultText;

    {
        QMutexLocker<QMutex> locker( &apiMutex() );
        js_config config;
        js_config_init( &config );
        js_config_load( &config, configName.constData() );

        js_media media;
        js_media_init( &media );
        const QByteArray local = location.toUtf8();
        bool identified = js_identify_path( local.constData(), nullptr, &media ) == 0;
        jsxApplyOverride( media, location );
        if ( identified ) {
            media.duration = lengthSeconds > 0 ? lengthSeconds : 0.0;
            if ( !media.imdb ) {
                js_resolve_config resolver;
                js_resolve_config_init( &resolver );
                resolver.tmdb_key = config.providers.tmdb_key;
                resolver.timeout_sec = config.providers.timeout_sec;
                js_resolve_media( &media, &resolver );
            }
            QStringList notes;
            bool accepted = false;
            static const char *const order[] = { "introdb", "theintrodb", "skipdb" };
            for ( const char *name : order ) {
                if ( !js_provider_supports_submission( name, (js_segment_kind)kind ) ) {
                    notes << QString::fromLatin1( name ) + ": Segmenttyp nicht unterstützt";
                    continue;
                }
                if ( kind == JS_SEG_POST_CREDITS && strcmp( name, "introdb" ) == 0 && media.is_tv ) {
                    notes << QStringLiteral( "introdb: Post-Credits nur für Filme" );
                    continue;
                }
                const char *key = strcmp( name, "introdb" ) == 0 ? config.providers.introdb_key
                                : strcmp( name, "theintrodb" ) == 0 ? config.providers.theintrodb_key
                                : config.providers.skipdb_key;
                if ( key == NULL || *key == '\0' ) {
                    notes << QString::fromLatin1( name ) + ": kein API-Key";
                    continue;
                }
                char *payload = nullptr;
                if ( js_provider_submission_payload( name, &media, (js_segment_kind)kind,
                                                     start, end, media.duration, &payload ) != 0 ) {
                    notes << QString::fromLatin1( name ) + ": Medien-Daten unvollständig";
                    continue;
                }
                free( payload );
                js_submit_result result;
                memset( &result, 0, sizeof result );
                int rc = js_providers_submit( &media, (js_segment_kind)kind, start, end,
                                              &config.providers, name, &result );
                notes << QString::fromLatin1( name ) + ": " +
                         ( result.message[0] ? QString::fromUtf8( result.message )
                                             : ( rc == 0 ? QStringLiteral( "ok" ) : QStringLiteral( "fehler" ) ) );
                if ( rc == 0 ) accepted = true;
            }
            resultText = notes.join( QStringLiteral( "; " ) );

            QString path = jsxCachePath( "pending.json" );
            QJsonArray array = jsxReadArray( path );
            int found = -1;
            for ( int i = 0; i < array.size(); ++i ) {
                QJsonObject o = array.at( i ).toObject();
                if ( o.value( QStringLiteral( "uri" ) ).toString() == location &&
                     o.value( QStringLiteral( "kind" ) ).toInt() == kind &&
                     qAbs( o.value( QStringLiteral( "start" ) ).toDouble() - start ) < 0.01 &&
                     qAbs( o.value( QStringLiteral( "end" ) ).toDouble() - end ) < 0.01 ) {
                    found = i;
                    break;
                }
            }
            if ( accepted ) {
                if ( found >= 0 ) { array.removeAt( found ); jsxWriteArray( path, array ); }
                qInfo().noquote() << "JumpSkip: Meldung gesendet:" << resultText;
            } else {
                QJsonObject obj = found >= 0 ? array.at( found ).toObject() : QJsonObject();
                if ( found < 0 ) obj.insert( QStringLiteral( "created_at" ), QDateTime::currentSecsSinceEpoch() );
                obj.insert( QStringLiteral( "uri" ), location );
                obj.insert( QStringLiteral( "title" ), media.title ? QString::fromUtf8( media.title ) : QString() );
                obj.insert( QStringLiteral( "imdb" ), media.imdb ? QString::fromUtf8( media.imdb ) : QString() );
                obj.insert( QStringLiteral( "kind" ), kind );
                obj.insert( QStringLiteral( "start" ), start );
                obj.insert( QStringLiteral( "end" ), end );
                obj.insert( QStringLiteral( "duration" ), lengthSeconds );
                obj.insert( QStringLiteral( "last_error" ), resultText );
                if ( found >= 0 ) array.replace( found, obj ); else array.append( obj );
                jsxWriteArray( path, array );
                qWarning().noquote() << "JumpSkip: Meldung fehlgeschlagen (lokal gespeichert):" << resultText;
            }
        }
        js_media_free( &media );
        js_config_free( &config );
    }
    double length = lengthSeconds > 0 ? lengthSeconds : 0.0;
    m_pending = jsxPendingForUri( location, length );
    emit pendingChanged();
}

void JumpskipModel::sendPending()
{
    QJsonArray array = jsxReadArray( jsxCachePath( "pending.json" ) );
    for ( int i = 0; i < array.size(); ++i ) {
        QJsonObject obj = array.at( i ).toObject();
        submit( QUrl::fromLocalFile( obj.value( QStringLiteral( "uri" ) ).toString() ),
                obj.value( QStringLiteral( "kind" ) ).toInt(),
                obj.value( QStringLiteral( "start" ) ).toDouble(),
                obj.value( QStringLiteral( "end" ) ).toDouble(),
                obj.value( QStringLiteral( "duration" ) ).toInt() );
    }
}

QVariantMap JumpskipModel::mediaInfo( const QUrl &url ) const
{
    const QString location = url.isLocalFile() ? url.toLocalFile() : url.toString();
    QMutexLocker<QMutex> locker( &apiMutex() );
    js_media media;
    js_media_init( &media );
    const QByteArray local = location.toUtf8();
    if ( !location.isEmpty() )
        js_identify_path( local.constData(), nullptr, &media );
    jsxApplyOverride( media, location );
    QVariantMap map;
    map.insert( QStringLiteral( "title" ), media.title ? QString::fromUtf8( media.title ) : QString() );
    map.insert( QStringLiteral( "imdb" ), media.imdb ? QString::fromUtf8( media.imdb ) : QString() );
    map.insert( QStringLiteral( "year" ), media.year );
    map.insert( QStringLiteral( "season" ), media.season );
    map.insert( QStringLiteral( "episode" ), media.episode );
    js_media_free( &media );
    return map;
}

void JumpskipModel::saveMediaOverride( const QUrl &url, const QString &title,
                                        const QString &imdb, int year, int season,
                                        int episode )
{
    const QString location = url.isLocalFile() ? url.toLocalFile() : url.toString();
    QMutexLocker<QMutex> locker( &apiMutex() );
    QJsonObject overrides = jsxReadOverrides();
    QJsonObject entry;
    entry.insert( QStringLiteral( "title" ), title );
    entry.insert( QStringLiteral( "imdb" ), imdb );
    entry.insert( QStringLiteral( "year" ), year );
    entry.insert( QStringLiteral( "season" ), season );
    entry.insert( QStringLiteral( "episode" ), episode );
    overrides.insert( location, entry );
    QFile file( jsxCachePath( "media-overrides.json" ) );
    if ( file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
        file.write( QJsonDocument( overrides ).toJson( QJsonDocument::Compact ) );
}

QVariantMap JumpskipModel::autoCompleteMedia( const QUrl &url )
{
    const QString location = url.isLocalFile() ? url.toLocalFile() : url.toString();
    QVariantMap map = mediaInfo( url );
    QMutexLocker<QMutex> locker( &apiMutex() );
    js_config config;
    js_config_init( &config );
    QByteArray configName = configPath().toUtf8();
    js_config_load( &config, configName.constData() );
    js_media media;
    js_media_init( &media );
    const QByteArray local = location.toUtf8();
    bool ok = !location.isEmpty() && js_identify_path( local.constData(), nullptr, &media ) == 0;
    jsxApplyOverride( media, location );
    if ( ok && ( media.imdb == NULL || media.imdb[0] == '\0' ) ) {
        js_resolve_config resolver;
        js_resolve_config_init( &resolver );
        resolver.tmdb_key = config.providers.tmdb_key;
        resolver.timeout_sec = config.providers.timeout_sec;
        ok = js_resolve_media( &media, &resolver ) == 0;
    }
    map.insert( QStringLiteral( "title" ), media.title ? QString::fromUtf8( media.title ) : QString() );
    map.insert( QStringLiteral( "imdb" ), media.imdb ? QString::fromUtf8( media.imdb ) : QString() );
    map.insert( QStringLiteral( "year" ), media.year );
    map.insert( QStringLiteral( "season" ), media.season );
    map.insert( QStringLiteral( "episode" ), media.episode );
    map.insert( QStringLiteral( "message" ), ok ? QStringLiteral( "automatisch ergänzt" )
                                                : QStringLiteral( "automatische Ergänzung fehlgeschlagen" ) );
    js_media_free( &media );
    js_config_free( &config );
    return map;
}
