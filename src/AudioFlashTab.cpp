/*---------------------------------------------------------*\
| AudioFlashTab.cpp                                         |
|                                                           |
|   UI + effect loop for the AudioFlash plugin              |
|                                                           |
|   This program is free software; you can redistribute it  |
|   and/or modify it under the terms of the GNU General     |
|   Public License as published by the Free Software        |
|   Foundation; either version 2 of the License, or (at     |
|   your option) any later version.                         |
\*---------------------------------------------------------*/

#include "AudioFlashTab.h"
#include "AudioFlashPlugin.h"

#include <QColorDialog>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

#define FLASH_LOG_INFO(...)     if(AudioFlashPlugin::api) { AudioFlashPlugin::api->LogEntry(__FILE__, __LINE__, 3 /* LL_INFO */, __VA_ARGS__); }

/*---------------------------------------------------------*\
| Algorithm constants (same as the Python reference)        |
\*---------------------------------------------------------*/
static const double ATTACK_TAU     = 0.02;     /* rise time constant (s)                   */
static const double PEAK_TAU       = 1.8;      /* adaptive peak decay (s)                  */
static const double AVG_TAU        = 0.8;      /* slow average for onset detection (s)     */
static const double PEAK_FLOOR     = 0.02;     /* never let the peak go below this         */
static const double SILENCE_RMS    = 0.003;    /* ~ -50 dBFS                               */
static const double ONSET_RANGE    = 0.5;      /* rise above trigger ratio to full bright  */
static const double GAMMA          = 1.35;

static QString ColorHex(int r, int g, int b)
{
    return(QString("#%1%2%3")
           .arg(r, 2, 16, QChar('0'))
           .arg(g, 2, 16, QChar('0'))
           .arg(b, 2, 16, QChar('0')).toUpper());
}

static QString ColorCss(int r, int g, int b)
{
    return(QString("background:%1; border:1px solid #444;").arg(ColorHex(r, g, b)));
}

static std::string LowerAscii(std::string s)
{
    for(char& c : s)
    {
        if(c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return(s);
}

AudioFlashTab::AudioFlashTab(QWidget* parent)
    : QWidget(parent)
{
    /*-----------------------------------------------------*\
    | Load settings before building the UI so the widgets    |
    | (audio source combo, sliders) show the saved values.   |
    \*-----------------------------------------------------*/
    LoadSettings();
    BuildUi();

    for(unsigned int i = 0; i < mode_box->count(); i++)
    {
        if(mode_box->itemData(i).toString().toStdString() == settings.mode)
        {
            mode_box->setCurrentIndex(int(i));
            break;
        }
    }

    ApplyColorToUi();
    UpdateSliderLabels();
    ResolveControllers();

    ui_timer = new QTimer(this);
    connect(ui_timer, &QTimer::timeout, this, &AudioFlashTab::RefreshStatus);
    ui_timer->start(80);

    /*-----------------------------------------------------*\
    | Resume flashing automatically if it was running when   |
    | OpenRGB last closed. Give OpenRGB a moment to finish   |
    | initialising devices first.                            |
    \*-----------------------------------------------------*/
    bool should_auto_start = false;
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        should_auto_start = settings.auto_start;
    }
    if(should_auto_start)
    {
        QTimer::singleShot(700, this, [this]()
        {
            bool should_start = false;
            {
                std::lock_guard<std::mutex> lock(settings_mutex);
                should_start = settings.auto_start;
            }
            if(should_start && !effect_running)
            {
                Start();
            }
        });
    }
}

AudioFlashTab::~AudioFlashTab()
{
    StopEffect();
}

/*---------------------------------------------------------*\
| Settings                                                  |
\*---------------------------------------------------------*/
void AudioFlashTab::LoadSettings()
{
    if(AudioFlashPlugin::api == nullptr)
    {
        return;
    }
    nlohmann::json j = AudioFlashPlugin::api->GetSettings("AudioFlashPlugin");
    if(!j.is_object() || j.empty())
    {
        return;
    }
    std::lock_guard<std::mutex> lock(settings_mutex);
    try
    {
        if(j.contains("mode") && j["mode"].is_string())                     settings.mode            = j["mode"].get<std::string>();
        if(j.contains("color") && j["color"].is_array() && j["color"].size() == 3)
        {
            settings.color_r = j["color"][0].get<int>();
            settings.color_g = j["color"][1].get<int>();
            settings.color_b = j["color"][2].get<int>();
        }
        if(j.contains("max_brightness") && j["max_brightness"].is_number()) settings.max_brightness = j["max_brightness"].get<int>();
        if(j.contains("sensitivity") && j["sensitivity"].is_number())       settings.sensitivity    = j["sensitivity"].get<int>();
        if(j.contains("decay") && j["decay"].is_number())                   settings.decay          = j["decay"].get<double>();
        if(j.contains("base_level") && j["base_level"].is_number())         settings.base_level     = j["base_level"].get<int>();
        if(j.contains("min_brightness") && j["min_brightness"].is_number()) settings.min_brightness = j["min_brightness"].get<int>();
        if(j.contains("audio_source_id") && j["audio_source_id"].is_string()) settings.audio_source_id = j["audio_source_id"].get<std::string>();
        if(j.contains("auto_start") && j["auto_start"].is_boolean())         settings.auto_start      = j["auto_start"].get<bool>();

        /*-------------------------------------------------*\
        | Migrate the old "app:<pid>" source id to           |
        | "appname:<exe>" so it survives app restarts.       |
        \*-----------------------------------------------------*/
        if(settings.audio_source_id.rfind("app:", 0) == 0)
        {
            const char* start = settings.audio_source_id.c_str() + 4;
            char* end = nullptr;
            unsigned long pid = strtoul(start, &end, 10);
            if(end != start && pid != 0)
            {
                std::string exe = AudioCapture::GetProcessNameUtf8(static_cast<unsigned int>(pid));
                if(!exe.empty())
                {
                    settings.audio_source_id = "appname:" + LowerAscii(exe);
                }
            }
        }
    }
    catch(...)
    {
    }
}

void AudioFlashTab::SaveSettings()
{
    if(AudioFlashPlugin::api == nullptr)
    {
        return;
    }
    nlohmann::json j;
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        j["mode"]           = settings.mode;
        j["color"]          = { settings.color_r, settings.color_g, settings.color_b };
        j["max_brightness"] = settings.max_brightness;
        j["sensitivity"]    = settings.sensitivity;
        j["decay"]          = settings.decay;
        j["base_level"]       = settings.base_level;
        j["min_brightness"]   = settings.min_brightness;
        j["audio_source_id"]  = settings.audio_source_id;
        j["auto_start"]       = settings.auto_start;
    }
    AudioFlashPlugin::api->SetSettings("AudioFlashPlugin", j);
    AudioFlashPlugin::api->SaveSettings();
}

/*---------------------------------------------------------*\
| Controllers                                               |
\*---------------------------------------------------------*/
void AudioFlashTab::ResolveControllers()
{
    controllers.clear();

    if(AudioFlashPlugin::api == nullptr)
    {
        return;
    }

    std::vector<RGBControllerInterface*> all = AudioFlashPlugin::api->GetRGBControllers();

    for(RGBControllerInterface* controller : all)
    {
        if(controller == nullptr || controller->GetHidden())
        {
            continue;
        }

        /*-------------------------------------------------*\
        | Only controllers that support Direct mode can be   |
        | driven per-LED by the plugin                       |
        \*-----------------------------------------------------*/
        bool has_direct = false;
        for(unsigned int i = 0; i < controller->GetModeCount(); i++)
        {
            if(controller->GetModeName(i) == "Direct")
            {
                has_direct = true;
                break;
            }
        }
        if(!has_direct)
        {
            continue;
        }

        controllers.push_back(controller);
    }

    int leds = 0;
    for(RGBControllerInterface* controller : controllers)
    {
        leds += int(controller->GetLEDCount());
    }
    device_led_count = leds;

    {
        std::lock_guard<std::mutex> lock(status_mutex);
        if(controllers.empty())
        {
            status_device_text = "未找到支持 Direct 模式的设备";
        }
        else
        {
            status_device_text = controllers[0]->GetName();
            if(controllers.size() > 1)
            {
                status_device_text += " 等 " + std::to_string(controllers.size()) + " 个设备";
            }
        }
    }

    FLASH_LOG_INFO("[AudioFlashPlugin] resolved %d controller(s), %d LED(s)",
                   int(controllers.size()), leds);
}

void AudioFlashTab::SetDirectMode()
{
    for(RGBControllerInterface* controller : controllers)
    {
        for(unsigned int i = 0; i < controller->GetModeCount(); i++)
        {
            if(controller->GetModeName(i) == "Direct")
            {
                controller->SetActiveMode(int(i));
                break;
            }
        }
    }
}

/*---------------------------------------------------------*\
| Start / stop                                              |
\*---------------------------------------------------------*/
void AudioFlashTab::Start()
{
    if(effect_running.exchange(true))
    {
        return;
    }

    ResolveControllers();
    SetDirectMode();

    /*-----------------------------------------------------*\
    | Apply the selected audio source before starting        |
    \*-----------------------------------------------------*/
    {
        std::string id;
        {
            std::lock_guard<std::mutex> lock(settings_mutex);
            id = settings.audio_source_id;
        }
        capture.SetSourceId(id);
    }

    capture.Start();
    effect_thread = std::thread(&AudioFlashTab::EffectLoop, this);

    /*-----------------------------------------------------*\
    | Remember that the effect should start automatically    |
    | the next time OpenRGB launches.                        |
    \*-----------------------------------------------------*/
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        settings.auto_start = true;
    }
    SaveSettings();

    if(hint_label != nullptr)
    {
        hint_label->setText("已启动：灯光正在跟随音乐闪烁。");
    }

    FLASH_LOG_INFO("[AudioFlashPlugin] effect started");
}

void AudioFlashTab::StopEffect()
{
    if(!effect_running.exchange(false))
    {
        return;
    }

    capture.Stop();
    if(effect_thread.joinable())
    {
        effect_thread.join();
    }

    /*-----------------------------------------------------*\
    | Leave the lights dark when stopping                   |
    \*-----------------------------------------------------*/
    for(RGBControllerInterface* controller : controllers)
    {
        controller->SetAllColors(0);
        controller->UpdateLEDs();
    }

    FLASH_LOG_INFO("[AudioFlashPlugin] effect stopped");
}

void AudioFlashTab::Stop()
{
    StopEffect();

    /*-----------------------------------------------------*\
    | Explicit stop: do not auto-start on the next launch.   |
    \*-----------------------------------------------------*/
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        settings.auto_start = false;
    }
    SaveSettings();

    if(hint_label != nullptr)
    {
        hint_label->setText("已停止：灯光已关闭。");
    }
}

void AudioFlashTab::Shutdown()
{
    StopEffect();
    SaveSettings();
}

/*---------------------------------------------------------*\
| Effect loop (runs in its own thread)                      |
\*---------------------------------------------------------*/
void AudioFlashTab::EffectLoop()
{
    double peak = PEAK_FLOOR;
    double avg  = 0.0;
    double env  = 0.0;

    auto last_time = std::chrono::steady_clock::now();

    while(effect_running)
    {
        AudioFlashSettings local;
        {
            std::lock_guard<std::mutex> lock(settings_mutex);
            local = settings;
        }

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - last_time).count();
        last_time = now;
        if(dt <= 0.0)
        {
            dt = 0.016;
        }

        double brightness = 0.0;

        if(local.mode == "off")
        {
            env = 0.0;
            brightness = 0.0;
        }
        else if(local.mode == "static")
        {
            brightness = local.max_brightness / 100.0;
            env = 0.0;
        }
        else /* music */
        {
            double rms = (double)capture.GetRms();
            if(rms < SILENCE_RMS)
            {
                rms = 0.0;
            }

            peak = std::max(rms, peak * std::exp(-dt / PEAK_TAU));
            peak = std::max(peak, PEAK_FLOOR);

            avg += (rms - avg) * (1.0 - std::exp(-dt / AVG_TAU));

            double onset_start = 1.6 - 1.1 * (local.sensitivity / 100.0);
            double base_level  = local.base_level / 100.0;
            double min_b       = local.min_brightness / 100.0;
            double max_b       = local.max_brightness / 100.0;

            double target = 0.0;
            if(rms > 0.0)
            {
                double level = std::min(1.0, rms / peak);
                double base  = base_level * std::max(0.0, std::min(1.0, (level - 0.25) / 0.75));

                double ratio = rms / std::max(avg, 0.004);
                double onset = std::max(0.0, std::min(1.0, (ratio - onset_start) / ONSET_RANGE));

                target = std::max(base, onset);
            }

            double tau   = (target > env) ? ATTACK_TAU : local.decay;
            double coeff = 1.0 - std::exp(-dt / tau);
            env += (target - env) * coeff;

            if(max_b < min_b)
            {
                brightness = max_b;
            }
            else
            {
                brightness = min_b + (max_b - min_b) * std::pow(std::max(0.0, env), GAMMA);
            }
        }

        /*-------------------------------------------------*\
        | Write the color to all LEDs                       |
        \*-----------------------------------------------------*/
        int r = int(std::lround(local.color_r * brightness));
        int g = int(std::lround(local.color_g * brightness));
        int b = int(std::lround(local.color_b * brightness));
        r = std::max(0, std::min(255, r));
        g = std::max(0, std::min(255, g));
        b = std::max(0, std::min(255, b));

        RGBColor color = (RGBColor)((b << 16) | (g << 8) | r);

        for(RGBControllerInterface* controller : controllers)
        {
            controller->SetAllColors(color);
            controller->UpdateLEDs();
        }

        meter_env      = (float)env;
        out_brightness = (float)brightness;

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

/*---------------------------------------------------------*\
| UI helpers                                                |
\*---------------------------------------------------------*/
void AudioFlashTab::ApplyColorToUiLocked()
{
    swatch->setStyleSheet(ColorCss(settings.color_r, settings.color_g, settings.color_b));
    hex_edit->setText(ColorHex(settings.color_r, settings.color_g, settings.color_b));
}

void AudioFlashTab::ApplyColorToUi()
{
    std::lock_guard<std::mutex> lock(settings_mutex);
    ApplyColorToUiLocked();
}

void AudioFlashTab::UpdateSliderLabels()
{
    std::lock_guard<std::mutex> lock(settings_mutex);
    bright_value->setText(QString("%1%").arg(settings.max_brightness));
    sens_value->setText(QString("%1").arg(settings.sensitivity));
    decay_value->setText(QString("%1s").arg(settings.decay, 0, 'f', 2));
    base_value->setText(QString("%1%").arg(settings.base_level));
    min_value->setText(QString("%1%").arg(settings.min_brightness));
}

void AudioFlashTab::RefreshStatus()
{
    meter_bar->setValue(int(std::max(0.0f, std::min(1.0f, meter_env.load())) * 100.0f));
    meter_value->setText(QString("%1%").arg(int(std::max(0.0f, std::min(1.0f, out_brightness.load())) * 100.0f)));

    std::string dev_text;
    {
        std::lock_guard<std::mutex> lock(status_mutex);
        dev_text = status_device_text;
    }

    conn_label->setText(QString("OpenRGB：%1 · %2 颗灯珠")
                        .arg(QString::fromStdString(dev_text))
                        .arg(device_led_count.load()));

    std::string audio_name = capture.GetDeviceName();
    audio_label->setText("当前采集：" + (audio_name.empty() ? QString("—") : QString::fromStdString(audio_name)));
}

/*---------------------------------------------------------*\
| Audio source combo: fill with all available endpoints      |
\*---------------------------------------------------------*/
void AudioFlashTab::PopulateAudioSources()
{
    if(source_box == nullptr)
    {
        return;
    }

    std::string selected_id;
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        selected_id = settings.audio_source_id;
    }

    QSignalBlocker blocker(source_box);
    source_box->clear();

    /*-----------------------------------------------------*\
    | First entry: follow the default playback device        |
    \*-----------------------------------------------------*/
    source_box->addItem("默认播放设备（自动跟随）", QString(""));

    std::vector<AudioSourceInfo> sources = AudioCapture::ListSources();

    /*-----------------------------------------------------*\
    | Render loopback devices (what you actually hear)       |
    \*-----------------------------------------------------*/
    for(const AudioSourceInfo& s : sources)
    {
        if(s.kind == 0)
        {
            QString label = QString("🔊 %1").arg(QString::fromStdString(s.name));
            if(s.is_default)
            {
                label += "（当前默认）";
            }
            source_box->addItem(label, QString::fromStdString(s.id));
        }
    }

    /*-----------------------------------------------------*\
    | Applications with an audio session (only their audio) |
    \*-----------------------------------------------------*/
    bool has_app = false;
    bool selected_app_present = false;

    auto ensure_app_separator = [&]()
    {
        if(!has_app)
        {
            has_app = true;
            source_box->insertSeparator(source_box->count());
        }
    };

    for(const AudioSourceInfo& s : sources)
    {
        if(s.kind == 2)
        {
            ensure_app_separator();
            if(s.id == selected_id)
            {
                selected_app_present = true;
            }
            source_box->addItem(QString("🎵 %1（仅此应用）")
                                    .arg(QString::fromStdString(s.name)),
                                QString::fromStdString(s.id));
        }
    }

    /*-----------------------------------------------------*\
    | Keep a saved app source selectable even when that app  |
    | is not running right now; capture will bind to it as   |
    | soon as it starts.                                     |
    \*-----------------------------------------------------*/
    if(!selected_app_present && selected_id.rfind("appname:", 0) == 0)
    {
        ensure_app_separator();
        QString exe = QString::fromStdString(selected_id.substr(8));
        source_box->addItem(QString("🎵 %1（仅此应用）").arg(exe),
                            QString::fromStdString(selected_id));
    }

    /*-----------------------------------------------------*\
    | Capture devices (microphones / line-in)                |
    \*-----------------------------------------------------*/
    bool has_cap = false;
    for(const AudioSourceInfo& s : sources)
    {
        if(s.kind == 1)
        {
            if(!has_cap)
            {
                has_cap = true;
                source_box->insertSeparator(source_box->count());
            }
            source_box->addItem(QString("🎤 %1").arg(QString::fromStdString(s.name)),
                                QString::fromStdString(s.id));
        }
    }

    /*-----------------------------------------------------*\
    | Restore selection; if the saved source vanished, fall  |
    | back to "默认播放设备" (index 0).                      |
    \*-----------------------------------------------------*/
    int idx = source_box->findData(QString::fromStdString(selected_id));
    if(idx < 0)
    {
        idx = 0;
        std::lock_guard<std::mutex> lock(settings_mutex);
        settings.audio_source_id.clear();
    }
    source_box->setCurrentIndex(idx);
}

void AudioFlashTab::RefreshAudioSources()
{
    /*-----------------------------------------------------*\
    | Re-scan endpoints and keep the current selection if    |
    | the device is still present.                           |
    \*-----------------------------------------------------*/
    std::string current;
    if(source_box != nullptr && source_box->currentIndex() >= 0)
    {
        current = source_box->currentData().toString().toStdString();
    }
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        settings.audio_source_id = current;
    }
    PopulateAudioSources();

    /*-----------------------------------------------------*\
    | If the selected source disappeared, the combo fell     |
    | back to the default device: tell the capture thread    |
    | and persist the change.                                |
    \*-----------------------------------------------------*/
    std::string after = (source_box != nullptr && source_box->currentIndex() >= 0)
                        ? source_box->currentData().toString().toStdString()
                        : std::string();
    if(after != current)
    {
        capture.SetSourceId(after);
        SaveSettings();
    }

    /*-----------------------------------------------------*\
    | Force the capture thread to re-open the source so a    |
    | restarted app is re-bound to its new process.          |
    \*-----------------------------------------------------*/
    capture.Refresh();
}

/*---------------------------------------------------------*\
| UI construction                                           |
\*---------------------------------------------------------*/
void AudioFlashTab::BuildUi()
{
    QVBoxLayout* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    /*---------------- Mode group ----------------*/
    QGroupBox* mode_group = new QGroupBox("模式", this);
    QHBoxLayout* mode_layout = new QHBoxLayout(mode_group);

    mode_box = new QComboBox(mode_group);
    mode_box->addItem("音乐闪烁", "music");
    mode_box->addItem("固定颜色", "static");
    mode_box->addItem("关闭",     "off");
    mode_layout->addWidget(new QLabel("模式：", mode_group));
    mode_layout->addWidget(mode_box, 1);
    root->addWidget(mode_group);

    /*---------------- Color group ----------------*/
    QGroupBox* color_group = new QGroupBox("颜色", this);
    QVBoxLayout* color_layout = new QVBoxLayout(color_group);

    QHBoxLayout* color_row = new QHBoxLayout();
    swatch = new QLabel(color_group);
    swatch->setFixedSize(56, 30);
    swatch->setFrameShape(QFrame::Box);
    color_row->addWidget(swatch);

    hex_edit = new QLineEdit(color_group);
    hex_edit->setMaxLength(7);
    hex_edit->setFixedWidth(96);
    hex_edit->setFont(QFont("Consolas", 11));
    color_row->addWidget(hex_edit);

    pick_color_btn = new QPushButton("选色…", color_group);
    color_row->addWidget(pick_color_btn);
    color_row->addStretch(1);
    color_layout->addLayout(color_row);

    QHBoxLayout* preset_row = new QHBoxLayout();
    preset_row->addWidget(new QLabel("预设：", color_group));
    const char* presets[] = {
        "#66CCFF", "#FFFFFF", "#FF3366", "#FF6600",
        "#FFCC00", "#33FF66", "#3366FF", "#AA66FF"
    };
    for(const char* preset : presets)
    {
        QPushButton* b = new QPushButton(color_group);
        b->setFixedSize(30, 22);
        b->setStyleSheet(QString("background:%1; border:1px solid #444;").arg(preset));
        connect(b, &QPushButton::clicked, this, [this, preset]()
        {
            hex_edit->setText(preset);
            hex_edit->returnPressed();
        });
        preset_row->addWidget(b);
    }
    preset_row->addStretch(1);
    color_layout->addLayout(preset_row);
    root->addWidget(color_group);

    /*---------------- Brightness group ----------------*/
    QGroupBox* bright_group = new QGroupBox("亮度", this);
    QHBoxLayout* bright_row = new QHBoxLayout(bright_group);
    bright_slider = new QSlider(Qt::Horizontal, bright_group);
    bright_slider->setRange(0, 100);
    bright_value = new QLabel("100%", bright_group);
    bright_value->setFixedWidth(52);
    bright_row->addWidget(new QLabel("最大亮度", bright_group));
    bright_row->addWidget(bright_slider, 1);
    bright_row->addWidget(bright_value);
    root->addWidget(bright_group);

    /*---------------- Music response group ----------------*/
    QGroupBox* music_group = new QGroupBox("音乐响应", this);
    QVBoxLayout* music_layout = new QVBoxLayout(music_group);

    auto add_row = [&](const char* label, QSlider*& slider, QLabel*& value, int lo, int hi) -> QSlider*
    {
        QHBoxLayout* row = new QHBoxLayout();
        QLabel* lbl = new QLabel(label, music_group);
        lbl->setFixedWidth(64);
        slider = new QSlider(Qt::Horizontal, music_group);
        slider->setRange(lo, hi);
        value = new QLabel(music_group);
        value->setFixedWidth(52);
        row->addWidget(lbl);
        row->addWidget(slider, 1);
        row->addWidget(value);
        music_layout->addLayout(row);
        return(slider);
    };

    add_row("灵敏度",   sens_slider,  sens_value,  0, 100);
    add_row("闪烁回落", decay_slider, decay_value, 5, 50);    /* x100 seconds */
    add_row("音乐底亮", base_slider,  base_value,  0, 80);
    add_row("静音底光", min_slider,   min_value,   0, 20);
    root->addWidget(music_group);

    /*---------------- Status group ----------------*/
    QGroupBox* status_group = new QGroupBox("状态", this);
    QVBoxLayout* status_layout = new QVBoxLayout(status_group);

    QHBoxLayout* meter_row = new QHBoxLayout();
    meter_row->addWidget(new QLabel("实时电平", status_group));
    meter_bar = new QProgressBar(status_group);
    meter_bar->setRange(0, 100);
    meter_bar->setTextVisible(false);
    meter_row->addWidget(meter_bar, 1);
    meter_value = new QLabel("0%", status_group);
    meter_value->setFixedWidth(44);
    meter_row->addWidget(meter_value);
    status_layout->addLayout(meter_row);

    conn_label = new QLabel("OpenRGB：连接中…", status_group);
    audio_label = new QLabel("当前采集：—", status_group);
    status_layout->addWidget(conn_label);
    status_layout->addWidget(audio_label);

    /*-----------------------------------------------------*\
    | Audio source selector                                  |
    \*-----------------------------------------------------*/
    QHBoxLayout* source_row = new QHBoxLayout();
    source_row->addWidget(new QLabel("音频源：", status_group));
    source_box = new QComboBox(status_group);
    source_box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    source_row->addWidget(source_box, 1);
    source_refresh = new QPushButton("刷新", status_group);
    source_refresh->setFixedWidth(52);
    source_row->addWidget(source_refresh);
    status_layout->addLayout(source_row);

    root->addWidget(status_group);

    /*-----------------------------------------------------*\
    | Fill the audio source list now that widgets exist      |
    \*-----------------------------------------------------*/
    PopulateAudioSources();

    bool will_auto_start = false;
    {
        std::lock_guard<std::mutex> lock(settings_mutex);
        will_auto_start = settings.auto_start;
    }
    hint_label = new QLabel(will_auto_start
                            ? "正在自动启动…"
                            : "点「启动闪烁」后灯光才会跟随音乐。", this);
    hint_label->setStyleSheet("color: #888;");
    root->addWidget(hint_label);

    QHBoxLayout* btn_row = new QHBoxLayout();
    btn_row->addStretch(1);

    start_btn = new QPushButton("启动闪烁", this);
    stop_btn  = new QPushButton("停止闪烁", this);
    btn_row->addWidget(start_btn);
    btn_row->addWidget(stop_btn);
    root->addLayout(btn_row);
    root->addStretch(1);

    /*---------------- Wiring ----------------*/
    connect(start_btn, &QPushButton::clicked, this, [this]()
    {
        Start();
    });
    connect(stop_btn, &QPushButton::clicked, this, [this]()
    {
        Stop();
    });

    connect(source_box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int)
    {
        std::string id = source_box->currentData().toString().toStdString();
        {
            std::lock_guard<std::mutex> lock(settings_mutex);
            settings.audio_source_id = id;
        }
        capture.SetSourceId(id);
        SaveSettings();
    });

    connect(source_refresh, &QPushButton::clicked, this, [this]()
    {
        RefreshAudioSources();
    });

    connect(mode_box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int)
    {
        {
            std::lock_guard<std::mutex> lock(settings_mutex);
            settings.mode = mode_box->currentData().toString().toStdString();
        }
        SaveSettings();
    });

    connect(hex_edit, &QLineEdit::returnPressed, this, [this]()
    {
        QString t = hex_edit->text().trimmed();
        if(t.startsWith('#'))
        {
            t = t.mid(1);
        }
        bool ok = false;
        unsigned int v = t.toUInt(&ok, 16);
        if(ok && t.length() == 6)
        {
            {
                std::lock_guard<std::mutex> lock(settings_mutex);
                settings.color_r = int((v >> 16) & 0xFF);
                settings.color_g = int((v >> 8)  & 0xFF);
                settings.color_b = int(v & 0xFF);
            }
            ApplyColorToUi();
            SaveSettings();
        }
        else
        {
            ApplyColorToUi();
        }
    });

    connect(pick_color_btn, &QPushButton::clicked, this, [this]()
    {
        int r, g, b;
        {
            std::lock_guard<std::mutex> lock(settings_mutex);
            r = settings.color_r;
            g = settings.color_g;
            b = settings.color_b;
        }
        QColor c = QColorDialog::getColor(QColor(r, g, b), this, "选择灯光颜色");
        if(c.isValid())
        {
            {
                std::lock_guard<std::mutex> lock(settings_mutex);
                settings.color_r = c.red();
                settings.color_g = c.green();
                settings.color_b = c.blue();
            }
            ApplyColorToUi();
            SaveSettings();
        }
    });

    connect(bright_slider, &QSlider::valueChanged, this, [this](int v)
    {
        { std::lock_guard<std::mutex> lock(settings_mutex); settings.max_brightness = v; }
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(sens_slider, &QSlider::valueChanged, this, [this](int v)
    {
        { std::lock_guard<std::mutex> lock(settings_mutex); settings.sensitivity = v; }
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(decay_slider, &QSlider::valueChanged, this, [this](int v)
    {
        { std::lock_guard<std::mutex> lock(settings_mutex); settings.decay = v / 100.0; }
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(base_slider, &QSlider::valueChanged, this, [this](int v)
    {
        { std::lock_guard<std::mutex> lock(settings_mutex); settings.base_level = v; }
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(min_slider, &QSlider::valueChanged, this, [this](int v)
    {
        { std::lock_guard<std::mutex> lock(settings_mutex); settings.min_brightness = v; }
        UpdateSliderLabels();
        SaveSettings();
    });

    /*-----------------------------------------------------*\
    | Reflect initial settings into the widgets             |
    \*-----------------------------------------------------*/
    QSignalBlocker b1(bright_slider);
    QSignalBlocker b2(sens_slider);
    QSignalBlocker b3(decay_slider);
    QSignalBlocker b4(base_slider);
    QSignalBlocker b5(min_slider);
    bright_slider->setValue(settings.max_brightness);
    sens_slider->setValue(settings.sensitivity);
    decay_slider->setValue(int(std::lround(settings.decay * 100.0)));
    base_slider->setValue(settings.base_level);
    min_slider->setValue(settings.min_brightness);
}

/*---------------------------------------------------------*\
| Re-resolve the controller list after a device rescan      |
\*---------------------------------------------------------*/
void AudioFlashTab::RefreshControllers()
{
    if(!effect_running)
    {
        ResolveControllers();
    }
}
