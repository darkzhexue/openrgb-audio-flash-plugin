/*---------------------------------------------------------*\
| AudioFlashTab.h                                           |
|                                                           |
|   UI + effect loop for the AudioFlash plugin              |
|                                                           |
|   This program is free software; you can redistribute it  |
|   and/or modify it under the terms of the GNU General     |
|   Public License as published by the Free Software        |
|   Foundation; either version 2 of the License, or (at     |
|   your option) any later version.                         |
\*---------------------------------------------------------*/

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QWidget>

#include "AudioCapture.h"
#include "RGBControllerInterface.h"

struct AudioFlashSettings
{
    std::string mode            = "music";     /* music / static / off                      */
    int         color_r         = 0x66;
    int         color_g         = 0xCC;
    int         color_b         = 0xFF;
    int         max_brightness  = 100;         /* 0..100 %                                  */
    int         sensitivity     = 50;          /* 0..100                                    */
    double      decay           = 0.14;        /* seconds, 0.05..0.50                       */
    int         base_level      = 30;          /* 0..80 %                                   */
    int         min_brightness  = 4;           /* 0..20 %                                   */
    std::string audio_source_id;               /* "" = default device; "appname:<exe>" etc. */
    bool        auto_start      = true;        /* start flashing when the plugin loads      */
};

class AudioFlashTab : public QWidget
{
    Q_OBJECT

public:
    explicit AudioFlashTab(QWidget* parent = nullptr);
    ~AudioFlashTab();

    /*-----------------------------------------------------*\
    | Called by the plugin / tray / buttons. Start and Stop |
    | also persist the auto-start preference.               |
    \*-----------------------------------------------------*/
    void    Start();
    void    Stop();

    /*-----------------------------------------------------*\
    | Called by the plugin on unload: stop the effect       |
    | without clearing auto-start, and save settings.       |
    \*-----------------------------------------------------*/
    void    Shutdown();

    /*-----------------------------------------------------*\
    | Settings persistence                                  |
    \*-----------------------------------------------------*/
    void    LoadSettings();
    void    SaveSettings();

private:
    void    BuildUi();
    void    ApplyColorToUi();
    void    ApplyColorToUiLocked();
    void    UpdateSliderLabels();
    void    EffectLoop();
    void    StopEffect();

public slots:
    void    RefreshControllers();
    void    RefreshStatus();
    void    RefreshAudioSources();

private:
    void    PopulateAudioSources();

private:

    /*-----------------------------------------------------*\
    | Settings                                              |
    \*-----------------------------------------------------*/
    AudioFlashSettings      settings;
    std::mutex              settings_mutex;

    /*-----------------------------------------------------*\
    | Audio + effect engine                                 |
    \*-----------------------------------------------------*/
    AudioCapture            capture;
    std::thread             effect_thread;
    std::atomic<bool>       effect_running{false};

    /*-----------------------------------------------------*\
    | Shared display state (written by effect thread, read  |
    | by the UI timer)                                      |
    \*-----------------------------------------------------*/
    std::atomic<float>      meter_env{0.0f};
    std::atomic<float>      out_brightness{0.0f};
    std::atomic<int>        device_led_count{0};
    std::string             status_device_text;
    std::mutex              status_mutex;

    /*-----------------------------------------------------*\
    | Controllers selected for flashing                     |
    \*-----------------------------------------------------*/
    std::vector<RGBControllerInterface*> controllers;

    void    ResolveControllers();
    void    SetDirectMode();

    /*-----------------------------------------------------*\
    | UI widgets                                            |
    \*-----------------------------------------------------*/
    QComboBox*      mode_box         = nullptr;
    QLabel*         swatch           = nullptr;
    QLineEdit*      hex_edit         = nullptr;
    QPushButton*    pick_color_btn   = nullptr;
    QSlider*        bright_slider    = nullptr;
    QLabel*         bright_value     = nullptr;
    QSlider*        sens_slider      = nullptr;
    QLabel*         sens_value       = nullptr;
    QSlider*        decay_slider     = nullptr;
    QLabel*         decay_value      = nullptr;
    QSlider*        base_slider      = nullptr;
    QLabel*         base_value       = nullptr;
    QSlider*        min_slider       = nullptr;
    QLabel*         min_value        = nullptr;
    QProgressBar*   meter_bar        = nullptr;
    QLabel*         meter_value      = nullptr;
    QLabel*         conn_label       = nullptr;
    QLabel*         audio_label      = nullptr;
    QComboBox*      source_box       = nullptr;
    QPushButton*    source_refresh   = nullptr;
    QLabel*         hint_label       = nullptr;
    QPushButton*    start_btn        = nullptr;
    QPushButton*    stop_btn         = nullptr;
    QTimer*         ui_timer         = nullptr;
};
