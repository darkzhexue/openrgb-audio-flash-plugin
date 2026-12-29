/*---------------------------------------------------------*\
| AudioFlashPlugin.h                                        |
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

#pragma once

#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <QObject>
#include <QWidget>

#include "OpenRGBPluginInterface.h"
#include "RGBControllerInterface.h"

class AudioFlashTab;
class AudioCapture;

class AudioFlashPlugin : public QObject, public OpenRGBPluginInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OpenRGBPluginInterface_IID FILE "AudioFlashPlugin.json")
    Q_INTERFACES(OpenRGBPluginInterface)

public:
    AudioFlashPlugin();
    ~AudioFlashPlugin();

    /*-----------------------------------------------------*\
    | Plugin interface                                      |
    \*-----------------------------------------------------*/
    OpenRGBPluginInfo   GetPluginInfo()                 override;
    unsigned int        GetPluginAPIVersion()           override;

    void                Load(OpenRGBPluginAPIInterface* api_interface_ptr) override;
    QWidget*            GetWidget()                     override;
    QMenu*              GetTrayMenu()                   override;
    void                Unload()                        override;

    void                OnProfileAboutToLoad()          override {}
    void                OnProfileLoad(nlohmann::json)   override {}
    nlohmann::json      OnProfileSave()                 override { return nlohmann::json(); }
    unsigned char*      OnSDKCommand(unsigned int, unsigned char*, unsigned int*) override { return nullptr; }

    void                ProfileManagerUpdated(unsigned int)     override {}
    void                ResourceManagerUpdated(unsigned int)    override;
    void                SettingsManagerUpdated(unsigned int)    override {}

    /*-----------------------------------------------------*\
    | Plugin instance data                                  |
    \*-----------------------------------------------------*/
    static OpenRGBPluginAPIInterface*   api;
    static std::recursive_mutex        device_mutex;
    static unsigned int                device_revision;
    static bool                        detecting;

public slots:
    void                RefreshControllers();

private:
    AudioFlashTab*  tab     = nullptr;
};
