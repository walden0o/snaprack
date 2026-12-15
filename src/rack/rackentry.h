// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QPixmap>
#include <QSize>
#include <QString>

class QMimeData;

// True when the producer marked the content as off-limits to clipboard
// history tools (password managers, Klipper hints and friends).
[[nodiscard]] bool clipboardExcludedFromHistory(const QMimeData& data);

// Bounds of the downscaled preview every image entry keeps in memory. The
// rack list never draws it larger than 288x200 (and drag images use less).
inline constexpr int RackPreviewWidth = 288;
inline constexpr int RackPreviewHeight = 200;

// One rack or clipboard-history entry.
//
// Image entries keep only a downscaled preview in memory: the original file
// stays on disk and is decoded again when the entry is copied, dragged or
// opened, so a full history no longer pins every full-resolution screenshot in
// RAM. `fullImage` only holds the decoded original between adding an entry and
// persisting it, and is dropped once the payload is safely written. The
// preview is a QPixmap so the icon the rack list builds from it shares the
// same pixel data instead of duplicating every thumbnail.
struct RackEntry
{
    QString id;
    QString text;
    QPixmap preview;
    QSize imageSize;
    QString imagePath;
    QImage fullImage;
    QByteArray digest;
    QDateTime createdUtc;

    [[nodiscard]] bool isImage() const
    {
        return !preview.isNull() || !fullImage.isNull() || !imagePath.isEmpty();
    }

    // The full-resolution image, loading it from disk when it is not in
    // memory any more. Falls back to the preview if the payload cannot be read.
    [[nodiscard]] QImage loadFullImage() const
    {
        if (!fullImage.isNull()) {
            return fullImage;
        }
        if (imagePath.isEmpty()) {
            return preview.toImage();
        }
        QImage image(imagePath);
        return image.isNull() ? preview.toImage() : image;
    }

    [[nodiscard]] qint64 byteSize() const
    {
        return qint64(preview.width()) * preview.height() * 4 +
               text.size() * qint64(sizeof(QChar));
    }
};
