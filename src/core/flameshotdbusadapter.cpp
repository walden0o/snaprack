// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2017-2019 Alejandro Sirgo Rica & Contributors

#include "flameshotdbusadapter.h"
#include "core/flameshot.h"
#include "core/flameshotdaemon.h"

FlameshotDBusAdapter::FlameshotDBusAdapter(QObject* parent)
  : QDBusAbstractAdaptor(parent)
{}

FlameshotDBusAdapter::~FlameshotDBusAdapter() = default;

void FlameshotDBusAdapter::captureScreen()
{
    Flameshot::instance()->gui(CaptureRequest(CaptureRequest::GRAPHICAL_MODE));
}

void FlameshotDBusAdapter::attachScreenshotToClipboard(const QByteArray& data)
{
    FlameshotDaemon::instance()->attachScreenshotToClipboard(data);
}

void FlameshotDBusAdapter::attachTextToClipboard(const QString& text,
                                                 const QString& notification)
{
    FlameshotDaemon::instance()->attachTextToClipboard(text, notification);
}

void FlameshotDBusAdapter::attachPin(const QByteArray& data)
{
    FlameshotDaemon::instance()->attachPin(data);
}

void FlameshotDBusAdapter::hangScreenshot(const QByteArray& data)
{
    FlameshotDaemon::instance()->attachRack(data);
}

bool FlameshotDBusAdapter::rackCaptureActive(bool active)
{
    FlameshotDaemon::instance()->applyRackCaptureActive(active);
    return true;
}

bool FlameshotDBusAdapter::rackSettingsActive(bool active,
                                              const QString& caller)
{
    FlameshotDaemon::instance()->applyRackSettingsActive(active, caller);
    return true;
}
