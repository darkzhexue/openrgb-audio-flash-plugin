/*---------------------------------------------------------*\
| AudioFlashPlugin.cpp                                      |
|                                                           |
|   OpenRGB plugin: make RGB lighting flash to the beat of  |
|   system audio (WASAPI loopback + onset envelope)         |
|                                                           |
|   This program is free software; you can redistribute it  |
|   and/or modify it under the terms of the GNU General     |
|   Public License as published by the Free Software        |
|   Foundation; either version 2 of the License, or (at     |
|   your option) any later version.                         |
\*---------------------------------------------------------*/

#include "AudioFlashPlugin.h"
#include "AudioFlashTab.h"

#include <QMenu>
#include <QPainter>
#include <QPixmap>

#include "ResourceManagerCallback.h"

#define PLUGIN_NAME     "Audio Flash"
#define PLUGIN_DESC     "Music-reactive lighting and a per-region RGB keyframe editor"
#define PLUGIN_VERSION  "2.0.0"
#define PLUGIN_URL      "https://github.com/darkzhexue/openrgb-audio-flash-plugin"

OpenRGBPluginAPIInterface* AudioFlashPlugin::api      = nullptr;
std::recursive_mutex       AudioFlashPlugin::device_mutex;
unsigned int               AudioFlashPlugin::device_revision = 0;
bool                       AudioFlashPlugin::detecting = false;

AudioFlashPlugin::AudioFlashPlugin()
{
}

AudioFlashPlugin::~AudioFlashPlugin()
{
    Unload();
}

/*---------------------------------------------------------*\
| Plugin information                                        |
\*---------------------------------------------------------*/
static QImage MakeTabIcon()
{
    QImage img(64, 64, QImage::Format_RGB32);
    img.fill(qRgb(0x66, 0xCC, 0xFF));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(QColor(0x0C, 0x26, 0x42));
    p.setPen(Qt::NoPen);
    p.drawEllipse(3, 3, 58, 58);
    p.setBrush(QColor(0x66, 0xCC, 0xFF));
    p.drawRect(16, 30, 6, 18);
    p.drawRect(26, 18, 6, 30);
    p.drawRect(36, 24, 6, 24);
    p.drawRect(46, 34, 6, 14);
    return(img);
}

OpenRGBPluginInfo AudioFlashPlugin::GetPluginInfo()
{
    OpenRGBPluginInfo info;

    info.Name             = PLUGIN_NAME;
    info.Description      = PLUGIN_DESC;
    info.Version          = PLUGIN_VERSION;
    info.Commit           = "";
    info.URL              = PLUGIN_URL;

    info.Label            = "Audio Flash";
    info.Location         = OPENRGB_PLUGIN_LOCATION_TOP;

    info.Icon             = MakeTabIcon();
    info.TabIconString    = "";
    info.TabIcon          = MakeTabIcon();

    info.ProtocolVersion  = 2;

    return(info);
}

unsigned int AudioFlashPlugin::GetPluginAPIVersion()
{
    return(OPENRGB_PLUGIN_API_VERSION);
}

/*---------------------------------------------------------*\
| Plugin lifecycle                                          |
\*---------------------------------------------------------*/
void AudioFlashPlugin::Load(OpenRGBPluginAPIInterface* api_interface_ptr)
{
    api = api_interface_ptr;

    if(api != nullptr)
    {
        api->LogEntry(__FILE__, __LINE__, 3 /* LL_INFO */,
                      "[AudioFlashPlugin] version %s loaded (plugin API %d)",
                      PLUGIN_VERSION, OPENRGB_PLUGIN_API_VERSION);
    }

    tab = new AudioFlashTab();
}

QWidget* AudioFlashPlugin::GetWidget()
{
    return(tab);
}

QMenu* AudioFlashPlugin::GetTrayMenu()
{
    if(tab == nullptr)
    {
        return(nullptr);
    }

    QMenu* menu = new QMenu("Audio Flash", tab);

    QAction* start_action = new QAction("启动闪烁", menu);
    QAction* stop_action  = new QAction("停止闪烁", menu);

    connect(start_action, &QAction::triggered, this, [this]()
    {
        if(tab != nullptr)
        {
            tab->Start();
        }
    });
    connect(stop_action, &QAction::triggered, this, [this]()
    {
        if(tab != nullptr)
        {
            tab->Stop();
        }
    });

    menu->addAction(start_action);
    menu->addAction(stop_action);
    return(menu);
}

void AudioFlashPlugin::Unload()
{
    if(tab != nullptr)
    {
        tab->Shutdown();
        delete tab;
        tab = nullptr;
    }
}

void AudioFlashPlugin::RefreshControllers()
{
    if(tab != nullptr)
    {
        tab->RefreshControllers();
    }
}

void AudioFlashPlugin::ResourceManagerUpdated(unsigned int update_reason)
{
    switch(update_reason)
    {
        case RESOURCEMANAGER_UPDATE_REASON_DETECTION_STARTED:
        case RESOURCEMANAGER_UPDATE_REASON_DETECTION_COMPLETE:
        case RESOURCEMANAGER_UPDATE_REASON_DEVICE_LIST_UPDATED:
        {
            std::lock_guard lock(device_mutex);
            if(update_reason == RESOURCEMANAGER_UPDATE_REASON_DETECTION_STARTED) detecting = true;
            if(update_reason == RESOURCEMANAGER_UPDATE_REASON_DETECTION_COMPLETE) detecting = false;
            ++device_revision;
            break;
        }
        default:
            return;
    }
    QMetaObject::invokeMethod(this, "RefreshControllers", Qt::QueuedConnection);
}
