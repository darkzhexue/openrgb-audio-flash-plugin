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

#include <string>

#include <QComboBox>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QWidget>

#include "AudioCapture.h"
#include "LightingScene.h"

class LightingEditor;

struct AudioFlashSettings
{
    std::string mode            = "music";     /* music / static / off / timeline           */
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
    int         playback_speed  = Lighting::NormalPlaybackSpeed;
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
    void    UpdateSliderLabels();
    void    EffectTick();
    void    StopEffect();
    void    RebuildOutputLayers();
    void    UpdateHint();
    void    UpdateInputs(qint64 now, bool output);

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
    std::vector<Lighting::Scene> saved_scenes;
    int                     saved_scene = 0;

    /*-----------------------------------------------------*\
    | Audio + effect engine                                 |
    \*-----------------------------------------------------*/
    AudioCapture            capture;
    QTimer*                 effect_timer = nullptr;
    QTimer*                 speed_save_timer = nullptr;
    QElapsedTimer           input_clock;
    Lighting::PlaybackClock output_position;
    qint64                  last_frame = 0;
    bool                    effect_running = false;
    bool                    capture_active = false;
    Lighting::Scene         output_scene;
    Lighting::Inputs        inputs;
    std::array<bool, 256>   keys_down{};
    qint64                  last_input = 0;
    qint64                  last_ambient = -1000;

    /*-----------------------------------------------------*\
    | Effect state                                          |
    \*-----------------------------------------------------*/
    double                  peak = 0.02;
    double                  average = 0.0;
    double                  meter_env = 0.0;
    double                  out_brightness = 0.0;
    int                     device_led_count = 0;
    std::string             status_device_text;

    /*-----------------------------------------------------*\
    | Controllers selected for flashing                     |
    \*-----------------------------------------------------*/
    struct DeviceOutput
    {
        RGBControllerInterface* controller = nullptr;
        Lighting::Device device;
        int directMode = -1;
        Lighting::Pixels previous;
        Lighting::Pixels rendered;
        std::vector<Lighting::Layer> layers;
        bool legacy = false;
        bool modePrepared = false;
    };
    std::vector<DeviceOutput> controllers;
    unsigned int controller_revision = 0;

    void    ResolveControllers();
    bool    DevicesReady() const;
    void    ApplyFrame(DeviceOutput& device, bool timeline, RGBColor legacyColor, qint64 time, double master);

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
    LightingEditor* editor           = nullptr;
};
