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
#include "LightingEditor.h"

#include <QColorDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QProgressBar>
#include <QScrollArea>
#include <QScreen>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <windows.h>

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
    input_clock.start();
    output_position.SetSpeed(settings.playback_speed, input_clock.elapsed());
    BuildUi();
    if(output_scene.name.empty()) output_scene = editor->ActiveScene();

    ApplyColorToUi();
    UpdateSliderLabels();
    ResolveControllers();
    UpdateHint();

    effect_timer = new QTimer(this);
    effect_timer->setTimerType(Qt::PreciseTimer);
    effect_timer->setInterval(20);
    connect(effect_timer, &QTimer::timeout, this, &AudioFlashTab::EffectTick);
    effect_timer->start();

    ui_timer = new QTimer(this);
    connect(ui_timer, &QTimer::timeout, this, &AudioFlashTab::RefreshStatus);
    ui_timer->start(80);

    /*-----------------------------------------------------*\
    | Resume flashing automatically if it was running when   |
    | OpenRGB last closed. Give OpenRGB a moment to finish   |
    | initialising devices first.                            |
    \*-----------------------------------------------------*/
    if(settings.auto_start)
    {
        QTimer::singleShot(700, this, [this]()
        {
            if(settings.auto_start && !effect_running)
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
        if(j.contains("playback_speed_percent") && j["playback_speed_percent"].is_number_integer())
        {
            auto speed = j["playback_speed_percent"].get<double>();
            settings.playback_speed = int(std::clamp(speed, double(Lighting::MinPlaybackSpeed), double(Lighting::MaxPlaybackSpeed)));
        }
        if(j.contains("active_scene") && j["active_scene"].is_number_integer()) saved_scene = j["active_scene"].get<int>();
        if(j.contains("output_scene"))
        {
            auto output = Lighting::Decode(j["output_scene"]);
            if(output) output_scene = std::move(*output);
        }
        if(j.contains("scenes") && j["scenes"].is_array())
        {
            for(const auto& value : j["scenes"])
            {
                if(saved_scenes.size() >= Lighting::MaxScenes) break;
                auto scene = Lighting::Decode(value);
                if(scene) saved_scenes.push_back(std::move(*scene));
            }
        }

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
    if(speed_save_timer) speed_save_timer->stop();
    if(AudioFlashPlugin::api == nullptr)
    {
        return;
    }
    nlohmann::json j;
    {
        j["mode"]           = settings.mode;
        j["color"]          = { settings.color_r, settings.color_g, settings.color_b };
        j["max_brightness"] = settings.max_brightness;
        j["sensitivity"]    = settings.sensitivity;
        j["decay"]          = settings.decay;
        j["base_level"]       = settings.base_level;
        j["min_brightness"]   = settings.min_brightness;
        j["audio_source_id"]  = settings.audio_source_id;
        j["auto_start"]       = settings.auto_start;
        j["playback_speed_percent"] = settings.playback_speed;
        if(editor)
        {
            j["active_scene"] = editor->ActiveIndex();
            j["scenes"] = nlohmann::json::array();
            for(const auto& scene : editor->Scenes()) j["scenes"].push_back(Lighting::Encode(scene));
            j["output_scene"] = Lighting::Encode(output_scene);
        }
    }
    AudioFlashPlugin::api->SetSettings("AudioFlashPlugin", j);
    AudioFlashPlugin::api->SaveSettings();
}

/*---------------------------------------------------------*\
| Controllers                                               |
\*---------------------------------------------------------*/
void AudioFlashTab::ResolveControllers()
{
    auto* api = AudioFlashPlugin::api;
    if(!api) return;

    unsigned int revision;
    {
        std::lock_guard lock(AudioFlashPlugin::device_mutex);
        if(AudioFlashPlugin::detecting) return;
        revision = AudioFlashPlugin::device_revision;
    }
    auto all = api->GetRGBControllers();
    std::lock_guard lock(AudioFlashPlugin::device_mutex);
    if(revision != AudioFlashPlugin::device_revision) return;
    all.erase(std::remove_if(all.begin(), all.end(), [](auto* device)
    {
        return !device || device->GetHidden();
    }), all.end());

    auto devices = Lighting::DescribeDevices(all);
    std::vector<DeviceOutput> updated;
    device_led_count = 0;
    for(size_t i = 0; i < devices.size(); ++i)
    {
        if(!devices[i].direct) continue;
        DeviceOutput entry;
        entry.controller = all[i];
        entry.device = devices[i];
        for(unsigned int m = 0; m < all[i]->GetModeCount(); ++m)
        {
            if(all[i]->GetModeName(m) == "Direct")
            {
                entry.directMode = int(m);
                break;
            }
        }
        auto old = std::find_if(controllers.begin(), controllers.end(), [&](const DeviceOutput& item)
        {
            return item.controller == entry.controller && item.device.key == entry.device.key
                && controller_revision == revision;
        });
        if(old != controllers.end())
        {
            entry.previous = std::move(old->previous);
            entry.legacy = old->legacy;
            entry.modePrepared = old->modePrepared;
        }
        entry.previous.resize(entry.device.leds.size());
        entry.rendered.resize(entry.device.leds.size());
        device_led_count += int(entry.device.leds.size());
        updated.push_back(std::move(entry));
    }
    controllers = std::move(updated);
    controller_revision = revision;
    editor->SetDevices(std::move(devices));
    RebuildOutputLayers();

    status_device_text = controllers.empty() ? "未找到支持 Direct 模式的设备" : controllers.front().device.name;
    if(controllers.size() > 1) status_device_text += " 等 " + std::to_string(controllers.size()) + " 个设备";
    FLASH_LOG_INFO("[AudioFlashPlugin] resolved %d controller(s), %d LED(s)", int(controllers.size()), device_led_count);
    for(const auto& entry : controllers)
    {
        FLASH_LOG_INFO("[AudioFlashPlugin] Direct: %s (%d LEDs)", entry.device.name.c_str(), int(entry.device.leds.size()));
    }
}

bool AudioFlashTab::DevicesReady() const
{
    return !AudioFlashPlugin::detecting && controller_revision == AudioFlashPlugin::device_revision;
}

void AudioFlashTab::RebuildOutputLayers()
{
    for(auto& device : controllers)
    {
        device.layers = Lighting::Compile(output_scene, device.device);
    }
}

void AudioFlashTab::ApplyFrame(DeviceOutput& entry, bool timeline, RGBColor legacyColor, qint64 time, double master)
{
    auto* device = entry.controller;
    if(device->GetHidden() || device->GetLEDCount() != entry.rendered.size()) return;
    if(!timeline)
    {
        if(!entry.modePrepared && device->GetActiveMode() != entry.directMode) device->SetActiveMode(entry.directMode);
        entry.modePrepared = true;
        device->SetAllColors(legacyColor);
        device->UpdateLEDs();
        std::fill(entry.previous.begin(), entry.previous.end(), std::nullopt);
        entry.legacy = true;
        return;
    }

    entry.legacy = false;
    Lighting::Render(entry.rendered, output_scene, entry.layers, time, master, out_brightness, inputs);
    if(!entry.layers.empty() && !entry.modePrepared && device->GetActiveMode() != entry.directMode)
    {
        device->SetActiveMode(entry.directMode);
    }
    entry.modePrepared = !entry.layers.empty();
    bool changed = false;
    for(unsigned int led = 0; led < entry.rendered.size(); ++led)
    {
        auto next = entry.rendered[led];
        auto& previous = entry.previous[led];
        if(!next && !previous) continue;
        RGBColor current = device->GetColor(led);
        if(next)
        {
            if(!previous) previous = current;
        }
        else
        {
            next = previous;
            previous.reset();
        }
        if(current != *next)
        {
            device->SetColor(led, *next);
            changed = true;
        }
    }
    if(changed) device->UpdateLEDs();
}

void AudioFlashTab::Start()
{
    if(effect_running) return;

    ResolveControllers();
    capture.SetSourceId(settings.audio_source_id);
    capture.Start();
    capture_active = true;
    effect_running = true;
    peak = PEAK_FLOOR;
    average = meter_env = out_brightness = 0.0;
    last_frame = input_clock.elapsed();
    output_position.Reset(last_frame);
    EffectTick();

    settings.auto_start = true;
    SaveSettings();
    UpdateHint();
    FLASH_LOG_INFO("[AudioFlashPlugin] effect started");
}

void AudioFlashTab::StopEffect()
{
    if(!effect_running) return;
    effect_running = false;
    capture.Stop();
    capture_active = false;
    meter_env = out_brightness = 0.0;

    std::lock_guard lock(AudioFlashPlugin::device_mutex);
    if(DevicesReady())
    {
        for(auto& entry : controllers)
        {
            auto* device = entry.controller;
            if(device->GetHidden()) continue;
            if(entry.legacy)
            {
                device->SetAllColors(0);
                device->UpdateLEDs();
            }
            else
            {
                bool affected = false;
                const auto count = device->GetLEDCount();
                for(unsigned int led = 0; led < count && led < entry.previous.size(); ++led)
                {
                    if(!entry.previous[led]) continue;
                    device->SetColor(led, 0);
                    affected = true;
                }
                if(affected) device->UpdateLEDs();
            }
        }
    }
    for(auto& entry : controllers)
    {
        std::fill(entry.previous.begin(), entry.previous.end(), std::nullopt);
        entry.legacy = false;
        entry.modePrepared = false;
    }
    FLASH_LOG_INFO("[AudioFlashPlugin] effect stopped");
}

void AudioFlashTab::Stop()
{
    StopEffect();
    settings.auto_start = false;
    SaveSettings();
    UpdateHint();
    RefreshStatus();
}

void AudioFlashTab::Shutdown()
{
    StopEffect();
    capture.Stop();
    capture_active = false;
    SaveSettings();
}

void AudioFlashTab::EffectTick()
{
    const auto& local = settings;
    const bool preview = editor->IsPreviewPlaying();
    if(!effect_running && !preview)
    {
        if(capture_active)
        {
            capture.Stop();
            capture_active = false;
        }
        return;
    }
    const qint64 now = input_clock.elapsed();
    double dt = std::max(0.001, (now - last_frame) / 1000.0);
    last_frame = now;
    const bool timeline = effect_running && local.mode == "timeline";
    const double master = local.max_brightness / 100.0;
    const bool react = (effect_running && local.mode == "music") || (timeline && Lighting::NeedsAudio(output_scene))
                    || (preview && Lighting::NeedsAudio(editor->ActiveScene()));
    if(react && !capture_active)
    {
        capture.SetSourceId(settings.audio_source_id);
        capture.Start();
        capture_active = true;
    }
    if(react)
    {
        double rms = capture.GetRms();
        if(rms < SILENCE_RMS) rms = 0.0;
        peak = std::max({rms, peak * std::exp(-dt / PEAK_TAU), PEAK_FLOOR});
        average += (rms - average) * (1.0 - std::exp(-dt / AVG_TAU));

        double target = 0.0;
        if(rms > 0.0)
        {
            const double level = std::min(1.0, rms / peak);
            const double base = local.base_level / 100.0 * std::clamp((level - 0.25) / 0.75, 0.0, 1.0);
            const double ratio = rms / std::max(average, 0.004);
            const double onset_start = 1.6 - 1.1 * (local.sensitivity / 100.0);
            const double onset = std::clamp((ratio - onset_start) / ONSET_RANGE, 0.0, 1.0);
            target = std::max(base, onset);
        }
        const double tau = target > meter_env ? ATTACK_TAU : local.decay;
        meter_env += (target - meter_env) * (1.0 - std::exp(-dt / tau));
        const double minimum = std::min(master, local.min_brightness / 100.0);
        out_brightness = minimum + (master - minimum) * std::pow(std::max(0.0, meter_env), GAMMA);
    }
    else
    {
        meter_env = 0.0;
        out_brightness = local.mode == "off" ? 0.0 : master;
    }

    UpdateInputs(now, timeline);
    if(!effect_running) return;
    double legacyBrightness = local.mode == "music" ? out_brightness : (local.mode == "off" ? 0.0 : master);
    auto channel = [&](int value) { return int(std::lround(std::clamp(value * legacyBrightness, 0.0, 255.0))); };
    RGBColor legacyColor = ToRGBColor(channel(local.color_r), channel(local.color_g), channel(local.color_b));
    qint64 time = timeline ? output_position.Position(now) : 0;
    std::lock_guard lock(AudioFlashPlugin::device_mutex);
    if(!DevicesReady()) return;
    for(auto& entry : controllers)
    {
        ApplyFrame(entry, timeline, legacyColor, time, master);
    }
}

void AudioFlashTab::UpdateInputs(qint64 now, bool output)
{
    using Lighting::Effect;
    const auto& preview = editor->ActiveScene();
    bool previewing = editor->IsPreviewPlaying();
    auto used = [&](Effect effect)
    {
        return (output && Lighting::UsesEffect(output_scene, effect))
            || (previewing && Lighting::UsesEffect(preview, effect));
    };
    if(used(Effect::Reactive) || used(Effect::Ripple))
    {
        int dt = int(std::clamp(now - last_input, qint64(0), qint64(Lighting::MaxDuration)));
        for(auto& press : inputs.presses) press.age += dt;
        inputs.presses.erase(std::remove_if(inputs.presses.begin(), inputs.presses.end(),
                             [](const auto& press) { return press.age >= Lighting::MaxDuration; }), inputs.presses.end());
        std::array<bool, 256> mapped = Lighting::KeyboardKeys();
        for(int key = 0; key < int(keys_down.size()); ++key)
        {
            if(!mapped[key]) continue;
            bool down = (GetAsyncKeyState(key) & 0x8000) != 0;
            if(down && !keys_down[key])
            {
                if(inputs.presses.size() >= 24) inputs.presses.erase(inputs.presses.begin());
                inputs.presses.push_back({key, 0});
            }
            keys_down[key] = down;
        }
    }
    else
    {
        keys_down.fill(false);
        inputs.presses.clear();
    }
    last_input = now;
    if(used(Effect::Ambient) && now - last_ambient >= 180)
    {
        last_ambient = now;
        if(auto* screen = QGuiApplication::primaryScreen())
        {
            auto snapshot = screen->grabWindow(0).scaled(24, 16, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).toImage();
            if(!snapshot.isNull())
            {
                auto averageColor = [&](int x, int y, int width, int height)
                {
                    int r = 0, g = 0, b = 0;
                    for(int row = y; row < y + height; ++row)
                    {
                        for(int col = x; col < x + width; ++col)
                        {
                            auto color = snapshot.pixelColor(col, row);
                            r += color.red();
                            g += color.green();
                            b += color.blue();
                        }
                    }
                    int count = width * height;
                    return ToRGBColor(r / count, g / count, b / count);
                };
                inputs.ambient = {averageColor(8, 5, 8, 6), averageColor(0, 0, 8, 16), averageColor(16, 0, 8, 16),
                                  averageColor(8, 0, 8, 5), averageColor(8, 11, 8, 5)};
            }
        }
    }
    inputs.meter = std::clamp(meter_env, 0.0, 1.0);
    editor->SetInputs(inputs);
}

void AudioFlashTab::ApplyColorToUi()
{
    swatch->setStyleSheet(ColorCss(settings.color_r, settings.color_g, settings.color_b));
    hex_edit->setText(ColorHex(settings.color_r, settings.color_g, settings.color_b));
}

void AudioFlashTab::UpdateSliderLabels()
{
    bright_value->setText(QString("%1%").arg(settings.max_brightness));
    sens_value->setText(QString("%1").arg(settings.sensitivity));
    decay_value->setText(QString("%1s").arg(settings.decay, 0, 'f', 2));
    base_value->setText(QString("%1%").arg(settings.base_level));
    min_value->setText(QString("%1%").arg(settings.min_brightness));
}

void AudioFlashTab::RefreshStatus()
{
    bool stale = false;
    {
        std::lock_guard lock(AudioFlashPlugin::device_mutex);
        if(DevicesReady())
        {
            stale = std::any_of(controllers.begin(), controllers.end(), [](const DeviceOutput& entry)
            {
                return entry.controller->GetHidden() || entry.controller->GetLEDCount() != entry.device.leds.size();
            });
        }
        else stale = !AudioFlashPlugin::detecting;
    }
    if(stale) ResolveControllers();
    meter_bar->setValue(int(std::clamp(meter_env, 0.0, 1.0) * 100.0));
    meter_value->setText(QString("%1%").arg(int(std::clamp(out_brightness, 0.0, 1.0) * 100.0)));

    conn_label->setText(QString("OpenRGB：%1 · %2 颗灯珠")
                        .arg(QString::fromStdString(status_device_text))
                        .arg(device_led_count));

    std::string audio_name = capture.GetDeviceName();
    audio_label->setText("当前采集：" + (audio_name.empty() ? QString("—") : QString::fromStdString(audio_name)));
    bool scene = settings.mode == "timeline";
    bool mapped = std::any_of(controllers.begin(), controllers.end(), [](const auto& device) { return !device.layers.empty(); });
    auto active = scene && effect_running ? QString::fromStdString(output_scene.name) : QString();
    editor->SetPlaybackStatus(active, mapped, settings.max_brightness / 100.0, out_brightness,
                              (effect_running && (settings.mode == "music" || (scene && Lighting::NeedsAudio(output_scene))))
                               || (editor->IsPreviewPlaying() && Lighting::NeedsAudio(editor->ActiveScene())));
}

void AudioFlashTab::UpdateHint()
{
    start_btn->setEnabled(!effect_running);
    stop_btn->setEnabled(effect_running || settings.auto_start);
    if(!effect_running) hint_label->setText(settings.auto_start ? "正在自动启动…" : "输出已停止");
    else if(settings.mode == "timeline") hint_label->setText("正在输出 · " + QString::fromStdString(output_scene.name));
    else if(settings.mode == "static") hint_label->setText("正在输出固定颜色");
    else if(settings.mode == "off") hint_label->setText("已关灯");
    else hint_label->setText("正在输出音乐闪烁");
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

    const auto selected_id = settings.audio_source_id;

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
    settings.audio_source_id = current;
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
    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    auto* tabs = new QTabWidget(this);
    page->addWidget(tabs);
    auto* scroll = new QScrollArea(tabs);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* controls = new QWidget(scroll);
    scroll->setWidget(controls);
    tabs->addTab(scroll, "基础控制");
    editor = new LightingEditor(std::move(saved_scenes), saved_scene, settings.playback_speed, tabs);
    tabs->addTab(editor, "灯效编辑器");
    speed_save_timer = new QTimer(this);
    speed_save_timer->setSingleShot(true);
    speed_save_timer->setInterval(250);
    connect(speed_save_timer, &QTimer::timeout, this, &AudioFlashTab::SaveSettings);
    connect(editor, &LightingEditor::PlaybackSpeedChanged, this, [this](int percent)
    {
        output_position.SetSpeed(percent, input_clock.elapsed());
        settings.playback_speed = percent;
        speed_save_timer->start();
    });

    QVBoxLayout* root = new QVBoxLayout(controls);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    /*---------------- Mode group ----------------*/
    QGroupBox* mode_group = new QGroupBox("模式", this);
    QHBoxLayout* mode_layout = new QHBoxLayout(mode_group);

    mode_box = new QComboBox(mode_group);
    mode_box->addItem("音乐闪烁", "music");
    mode_box->addItem("固定颜色", "static");
    mode_box->addItem("关闭",     "off");
    mode_box->addItem("自定义灯效", "timeline");
    const int savedMode = mode_box->findData(QString::fromStdString(settings.mode));
    mode_box->setCurrentIndex(std::max(0, savedMode));
    if(savedMode < 0) settings.mode = "music";
    if(settings.mode == "timeline") tabs->setCurrentWidget(editor);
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

    hint_label = new QLabel(controls);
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
        settings.audio_source_id = id;
        capture.SetSourceId(id);
        SaveSettings();
    });

    connect(source_refresh, &QPushButton::clicked, this, [this]()
    {
        RefreshAudioSources();
    });

    connect(mode_box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int)
    {
        settings.mode = mode_box->currentData().toString().toStdString();
        if(settings.mode == "timeline")
        {
            output_scene = editor->ActiveScene();
            RebuildOutputLayers();
        }
        if(effect_running)
        {
            output_position.Reset(input_clock.elapsed());
            for(auto& device : controllers) device.modePrepared = false;
        }
        UpdateHint();
        SaveSettings();
    });
    connect(editor, &LightingEditor::Changed, this, [this]()
    {
        SaveSettings();
    });
    connect(editor, &LightingEditor::OutputRequested, this, [this]()
    {
        output_scene = editor->ActiveScene();
        RebuildOutputLayers();
        mode_box->setCurrentIndex(mode_box->findData("timeline"));
        if(effect_running)
        {
            output_position.Reset(input_clock.elapsed());
            EffectTick();
        }
        else Start();
        UpdateHint();
        SaveSettings();
        RefreshStatus();
    });
    connect(editor, &LightingEditor::StopRequested, this, &AudioFlashTab::Stop);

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
            settings.color_r = int((v >> 16) & 0xFF);
            settings.color_g = int((v >> 8)  & 0xFF);
            settings.color_b = int(v & 0xFF);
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
        QColor c = QColorDialog::getColor(QColor(settings.color_r, settings.color_g, settings.color_b), this, "选择灯光颜色");
        if(c.isValid())
        {
            settings.color_r = c.red();
            settings.color_g = c.green();
            settings.color_b = c.blue();
            ApplyColorToUi();
            SaveSettings();
        }
    });

    connect(bright_slider, &QSlider::valueChanged, this, [this](int v)
    {
        settings.max_brightness = v;
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(sens_slider, &QSlider::valueChanged, this, [this](int v)
    {
        settings.sensitivity = v;
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(decay_slider, &QSlider::valueChanged, this, [this](int v)
    {
        settings.decay = v / 100.0;
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(base_slider, &QSlider::valueChanged, this, [this](int v)
    {
        settings.base_level = v;
        UpdateSliderLabels();
        SaveSettings();
    });
    connect(min_slider, &QSlider::valueChanged, this, [this](int v)
    {
        settings.min_brightness = v;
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
    ResolveControllers();
}
