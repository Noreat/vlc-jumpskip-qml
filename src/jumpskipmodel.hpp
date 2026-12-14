/*****************************************************************************
 * jumpskipmodel.hpp : JumpSkip data model for the VLC 4 QML interface
 *****************************************************************************
 * Copyright (C) 2026 the vlc-jumpskip-qml authors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *****************************************************************************/

#ifndef VLC_QT_JUMPSKIPMODEL_HPP_
#define VLC_QT_JUMPSKIPMODEL_HPP_

#include <QAtomicInt>
#include <QtQml/qqmlregistration.h>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

/*
 * QML singleton. The QML layer calls load() when the input changes, reads
 * segments (normalized 0..1) for the seek bar and uses autoSkip/skipTypes
 * for automatic skipping.
 */
class JumpskipModel : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Jumpskip)
    QML_SINGLETON
    Q_PROPERTY(QVariantList segments READ segments NOTIFY segmentsChanged)
    Q_PROPERTY(bool autoSkip READ autoSkip WRITE setAutoSkip NOTIFY autoSkipChanged)
    Q_PROPERTY(QStringList skipTypes READ skipTypes WRITE setSkipTypes NOTIFY skipTypesChanged)
    Q_PROPERTY(QVariantList suggestions READ suggestions NOTIFY suggestionsChanged)
    Q_PROPERTY(QVariantList pending READ pending NOTIFY pendingChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingChanged)

public:
    explicit JumpskipModel( QObject *parent = nullptr );

    QVariantList segments() const { return m_segments; }
    bool autoSkip() const { return m_autoSkip; }
    void setAutoSkip( bool value );
    QStringList skipTypes() const { return m_skipTypes; }
    void setSkipTypes( const QStringList &types );

    /* Loads and caches the segments for url; lengthSeconds may be 0. */
    Q_INVOKABLE void load( const QUrl &url, int lengthSeconds );

    /* Read and write ~/.config/vlc-jumpskip/config.ini from QML. */
    Q_INVOKABLE QVariantMap settings() const;
    Q_INVOKABLE bool saveSettings( const QVariantMap &values );

    QVariantList suggestions() const { return m_suggestions; }
    QVariantList pending() const { return m_pending; }
    int pendingCount() const { return m_pending.size(); }

    Q_INVOKABLE void submit( const QUrl &url, int kind, double start, double end,
                             int lengthSeconds );
    Q_INVOKABLE void sendPending();
    Q_INVOKABLE QVariantMap mediaInfo( const QUrl &url ) const;
    Q_INVOKABLE void saveMediaOverride( const QUrl &url, const QString &title,
                                        const QString &imdb, int year,
                                        int season, int episode );
    Q_INVOKABLE QVariantMap autoCompleteMedia( const QUrl &url );

signals:
    void segmentsChanged();
    void autoSkipChanged();
    void skipTypesChanged();
    void suggestionsChanged();
    void pendingChanged();

private:
    void applySkipSettings( bool autoSkip, const QStringList &types );
    void persistSkip();

    QVariantList m_segments;
    QVariantList m_suggestions;
    QVariantList m_pending;
    bool         m_autoSkip;
    QStringList  m_skipTypes;
    QAtomicInt   m_generation;
};

#endif
