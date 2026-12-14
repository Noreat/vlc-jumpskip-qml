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

signals:
    void segmentsChanged();
    void autoSkipChanged();
    void skipTypesChanged();

private:
    void applySkipSettings( bool autoSkip, const QStringList &types );
    void persistSkip();

    QVariantList m_segments;
    bool         m_autoSkip;
    QStringList  m_skipTypes;
    QAtomicInt   m_generation;
};

#endif
