#include "LightingScene.h"

#include <QCryptographicHash>
#include <QColor>
#include <QString>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

#include <windows.h>

namespace Lighting
{
namespace
{
using Json = nlohmann::json;

Group Classify(device_type type)
{
    switch(type)
    {
        case DEVICE_TYPE_KEYBOARD:
        case DEVICE_TYPE_KEYPAD:
        case DEVICE_TYPE_LAPTOP:
            return Group::Keyboard;
        case DEVICE_TYPE_MOTHERBOARD:
        case DEVICE_TYPE_DRAM:
        case DEVICE_TYPE_GPU:
        case DEVICE_TYPE_COOLER:
        case DEVICE_TYPE_LEDSTRIP:
        case DEVICE_TYPE_STORAGE:
        case DEVICE_TYPE_CASE:
            return Group::Case;
        default:
            return Group::Other;
    }
}

std::string Key(const Json& fields)
{
    auto encoded = QByteArray::fromStdString(fields.dump(-1, ' ', false, Json::error_handler_t::replace));
    return QCryptographicHash::hash(encoded, QCryptographicHash::Sha256).toHex().toStdString();
}

int Bounded(const Json& value, int low, int high, int fallback)
{
    if(!value.is_number())
    {
        return fallback;
    }
    double number = value.get<double>();
    return std::isfinite(number) ? static_cast<int>(std::clamp(number, double(low), double(high))) : fallback;
}

const Json& Field(const Json& object, const char* key)
{
    static const Json missing;
    auto found = object.find(key);
    return found != object.end() ? *found : missing;
}

std::string String(const Json& object, const char* key)
{
    const auto& field = Field(object, key);
    return field.is_string() ? field.get<std::string>() : std::string();
}

bool Boolean(const Json& object, const char* key, bool fallback)
{
    const auto& field = Field(object, key);
    return field.is_boolean() ? field.get<bool>() : fallback;
}

std::vector<unsigned int> Span(unsigned int start, unsigned int count, size_t total)
{
    if(start >= total)
    {
        return {};
    }
    std::vector<unsigned int> leds(std::min(size_t(count), total - start));
    std::iota(leds.begin(), leds.end(), start);
    return leds;
}

int KeyCode(const std::string& label)
{
    auto key = QString::fromStdString(label).toUpper();
    if(key.startsWith("KEY: ")) key.remove(0, 5);
    if(key.size() == 1)
    {
        auto ch = key.front().unicode();
        if((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')) return ch;
        SHORT code = VkKeyScanW(static_cast<wchar_t>(ch));
        return code == -1 ? 0 : code & 0xff;
    }
    if(key.startsWith('F'))
    {
        bool valid;
        int number = key.mid(1).toInt(&valid);
        if(valid && number >= 1 && number <= 24) return VK_F1 + number - 1;
    }
    bool keypad = key.startsWith("KEYPAD ");
    if(keypad)
    {
        key.remove(0, 7);
        if(key.size() == 1 && key.front().isDigit()) return VK_NUMPAD0 + key.front().digitValue();
        if(key == "/") return VK_DIVIDE;
        if(key == "*") return VK_MULTIPLY;
        if(key == "-") return VK_SUBTRACT;
        if(key == "+") return VK_ADD;
        if(key == ".") return VK_DECIMAL;
    }
    static const std::map<QString, int> codes{
        {"ESCAPE", VK_ESCAPE}, {"TAB", VK_TAB}, {"CAPS LOCK", VK_CAPITAL}, {"SPACE", VK_SPACE},
        {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN}, {"BACKSPACE", VK_BACK}, {"INSERT", VK_INSERT},
        {"DELETE", VK_DELETE}, {"HOME", VK_HOME}, {"END", VK_END}, {"PAGE UP", VK_PRIOR}, {"PAGE DOWN", VK_NEXT},
        {"LEFT SHIFT", VK_LSHIFT}, {"RIGHT SHIFT", VK_RSHIFT}, {"LEFT CONTROL", VK_LCONTROL},
        {"RIGHT CONTROL", VK_RCONTROL}, {"LEFT ALT", VK_LMENU}, {"RIGHT ALT", VK_RMENU},
        {"LEFT WINDOWS", VK_LWIN}, {"RIGHT WINDOWS", VK_RWIN}, {"MENU", VK_APPS},
        {"UP ARROW", VK_UP}, {"DOWN ARROW", VK_DOWN}, {"LEFT ARROW", VK_LEFT}, {"RIGHT ARROW", VK_RIGHT},
        {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"NUM LOCK", VK_NUMLOCK}, {"SCROLL LOCK", VK_SCROLL}, {"PRINT SCREEN", VK_SNAPSHOT},
        {"PAUSE", VK_PAUSE}, {"ENTER (NUMPAD)", VK_RETURN}
    };
    auto found = codes.find(key);
    return found == codes.end() ? 0 : found->second;
}

std::vector<Layer::Position> Positions(const Device& device)
{
    std::vector<Layer::Position> result(device.leds.size());
    for(size_t i = 0; i < result.size(); ++i)
    {
        result[i] = {double(i) / std::max(1.0, double(result.size()) - 1), 0.5,
                     device.group == Group::Keyboard ? KeyCode(device.leds[i]) : 0};
    }
    for(const auto& zone : device.zones)
    {
        const auto& map = zone.matrix;
        if(!map.width || !map.height || map.map.size() != size_t(map.width) * map.height) continue;
        for(size_t i = 0; i < map.map.size(); ++i)
        {
            auto offset = map.map[i];
            auto led = size_t(zone.start) + offset;
            if(offset >= zone.count || led >= result.size()) continue;
            result[led].x = double(i % map.width) / std::max(1.0, double(map.width) - 1);
            result[led].y = double(i / map.width) / std::max(1.0, double(map.height) - 1);
        }
    }
    return result;
}

RGBColor BlendColor(RGBColor a, RGBColor b, double blend, double level)
{
    auto mix = [=](int first, int second) { return int(std::lround((first + (second - first) * blend) * level)); };
    return ToRGBColor(mix(RGBGetRValue(a), RGBGetRValue(b)), mix(RGBGetGValue(a), RGBGetGValue(b)),
                      mix(RGBGetBValue(a), RGBGetBValue(b)));
}

double Fract(double value)
{
    return value - std::floor(value);
}

double Random(unsigned int seed)
{
    seed ^= seed >> 16;
    seed *= 0x7feb352dU;
    seed ^= seed >> 15;
    return double(seed & 0xffff) / 65535.0;
}
}

std::vector<Device> DescribeDevices(const std::vector<RGBControllerInterface*>& controllers)
{
    std::vector<Device> devices;
    std::map<std::string, int> serialCounts;
    std::map<std::string, int> occurrences;
    std::vector<std::string> identities;
    identities.reserve(controllers.size());
    for(auto* controller : controllers)
    {
        auto serial = controller->GetSerial();
        identities.push_back(Key({controller->GetDeviceType(), controller->GetVendor(), controller->GetName(), serial}));
        if(!serial.empty())
        {
            ++serialCounts[identities.back()];
        }
    }

    for(size_t i = 0; i < controllers.size(); ++i)
    {
        auto* controller = controllers[i];
        Device device;
        device.name = controller->GetDisplayName();
        if(device.name.empty())
        {
            device.name = controller->GetName();
        }
        device.group = Classify(controller->GetDeviceType());
        auto identity = identities[i];
        if(serialCounts[identity] != 1)
        {
            identity = Key({identity, controller->GetLocation()});
        }
        int duplicate = occurrences[identity]++;
        device.key = duplicate ? Key({identity, duplicate}) : identity;

        for(unsigned int m = 0; m < controller->GetModeCount(); ++m)
        {
            if(controller->GetModeName(m) == "Direct")
            {
                device.direct = true;
                break;
            }
        }
        for(unsigned int l = 0, count = controller->GetLEDCount(); l < count; ++l)
        {
            device.leds.push_back(controller->GetLEDDisplayName(l));
        }
        std::map<std::string, int> zoneNames;
        for(unsigned int z = 0, count = controller->GetZoneCount(); z < count; ++z)
        {
            Zone zone;
            auto name = controller->GetZoneName(z);
            zone.key = Key({name, zoneNames[name]++});
            zone.name = controller->GetZoneDisplayName(z);
            if(zone.name.empty())
            {
                zone.name = name;
            }
            zone.start = controller->GetZoneStartIndex(z);
            zone.count = controller->GetZoneLEDsCount(z);
            zone.matrix = controller->GetZoneMatrixMap(z);
            std::map<std::string, int> segmentNames;
            for(unsigned int s = 0, segments = controller->GetZoneSegmentCount(z); s < segments; ++s)
            {
                auto label = controller->GetZoneSegmentName(z, s);
                zone.segments.push_back({Key({label, segmentNames[label]++}), label,
                                         controller->GetZoneSegmentStartIndex(z, s),
                                         controller->GetZoneSegmentLEDsCount(z, s)});
            }
            device.zones.push_back(std::move(zone));
        }
        devices.push_back(std::move(device));
    }
    return devices;
}

std::vector<unsigned int> Resolve(const Target& target, const Device& device)
{
    if(target.scope == Scope::Group)
    {
        return target.group == device.group ? Span(0, static_cast<unsigned int>(device.leds.size()), device.leds.size())
                                            : std::vector<unsigned int>{};
    }
    if(target.device != device.key)
    {
        return {};
    }
    if(target.scope == Scope::Device)
    {
        return Span(0, static_cast<unsigned int>(device.leds.size()), device.leds.size());
    }
    auto zone = std::find_if(device.zones.begin(), device.zones.end(), [&](const Zone& item)
    {
        return item.key == target.zone;
    });
    if(zone == device.zones.end() || zone->start >= device.leds.size())
    {
        return {};
    }
    auto count = static_cast<unsigned int>(std::min(size_t(zone->count), device.leds.size() - zone->start));
    if(target.scope == Scope::Zone)
    {
        return Span(zone->start, count, device.leds.size());
    }
    if(target.scope == Scope::Segment)
    {
        auto segment = std::find_if(zone->segments.begin(), zone->segments.end(), [&](const Segment& item)
        {
            return item.key == target.segment;
        });
        if(segment != zone->segments.end() && segment->start < count)
        {
            return Span(zone->start + segment->start, std::min(segment->count, count - segment->start), device.leds.size());
        }
        return {};
    }
    std::vector<unsigned int> leds;
    for(auto offset : target.pixels)
    {
        if(offset < count)
        {
            leds.push_back(zone->start + offset);
        }
    }
    return leds;
}

std::vector<Layer> Compile(const Scene& scene, const Device& device)
{
    std::vector<Layer> layers;
    std::vector<Layer::Position> positions;
    for(size_t i = 0; i < scene.tracks.size(); ++i)
    {
        const auto& track = scene.tracks[i];
        if(!HasTrack(track))
        {
            continue;
        }
        auto leds = Resolve(track.target, device);
        if(!leds.empty())
        {
            Layer layer{i, std::move(leds), {}, false, {}};
            if(track.pattern.effect != Effect::Keyframes)
            {
                if(positions.empty()) positions = Positions(device);
                layer.positions.reserve(layer.leds.size());
                for(auto led : layer.leds) layer.positions.push_back(positions[led]);
                layer.matrix = std::any_of(layer.positions.begin(), layer.positions.end(), [](const auto& point)
                {
                    return point.y != 0.5;
                });
                if(track.pattern.effect == Effect::Ripple)
                {
                    for(const auto& point : positions)
                    {
                        if(point.key) layer.keyOrigins.push_back(point);
                    }
                }
                // Normalize linear ranges to the selected region so short strips can show a full wave.
                if(device.group != Group::Keyboard && layer.positions.size() > 1)
                {
                    auto minmax = std::minmax_element(layer.positions.begin(), layer.positions.end(),
                        [](const auto& a, const auto& b) { return a.x < b.x; });
                    double first = minmax.first->x;
                    double distance = minmax.second->x - first;
                    if(distance > 0)
                    {
                        for(auto& point : layer.positions) point.x = (point.x - first) / distance;
                    }
                }
            }
            layers.push_back(std::move(layer));
        }
    }
    return layers;
}

RGBColor Sample(const Track& track, int time, double brightness)
{
    if(track.frames.empty())
    {
        return 0;
    }
    auto next = std::upper_bound(track.frames.begin(), track.frames.end(), time,
                                 [](int ms, const Frame& frame) { return ms < frame.time; });
    const Frame& a = next == track.frames.begin() ? *next : *std::prev(next);
    const Frame& b = next == track.frames.end() ? a : *next;
    double blend = 0.0;
    if(a.time != b.time && a.curve != Curve::Hold)
    {
        blend = double(time - a.time) / (b.time - a.time);
        if(a.curve == Curve::Smooth)
        {
            blend = blend * blend * (3.0 - 2.0 * blend);
        }
    }
    double level = (a.level + (b.level - a.level) * blend) / 100.0;
    double scale = std::clamp(brightness, 0.0, 1.0) * level;
    return BlendColor(a.color, b.color, blend, scale);
}

std::optional<RGBColor> SamplePattern(const Pattern& pattern, const Layer::Position& point,
                                     const Layer& layer, std::int64_t time, double brightness, const Inputs& inputs)
{
    constexpr double Tau = 6.283185307179586;
    double progress = double(time) / pattern.period;
    double phase = Fract(progress);
    double level = 1.0;
    double blend = 0.0;
    double width = pattern.width / 100.0;
    bool vertical = pattern.direction == Direction::Down || pattern.direction == Direction::Up;
    double axis = vertical && layer.matrix ? point.y : point.x;
    if(pattern.direction == Direction::Left || pattern.direction == Direction::Up) axis = 1.0 - axis;
    switch(pattern.effect)
    {
        case Effect::Wave:
        case Effect::Wheel:
        {
            if(pattern.effect == Effect::Wheel && layer.matrix)
            {
                axis = std::atan2(point.y - 0.5, point.x - 0.5) / Tau;
                if(pattern.direction == Direction::Left || pattern.direction == Direction::Up) axis = -axis;
            }
            phase = Fract(progress - axis);
            double crest = 0.5 + 0.5 * std::cos(Tau * phase);
            level = 0.06 + 0.94 * std::pow(crest, 1.0 + 5.0 * (1.0 - width));
            blend = 1.0 - crest;
            break;
        }
        case Effect::Breathing:
        {
            double beat = Fract(progress + 0.5);
            level = 0.5 - 0.5 * std::cos(Tau * beat);
            blend = 0.5 - 0.5 * std::cos(Tau * Fract(progress * 0.5));
            break;
        }
        case Effect::Spectrum:
            break;
        case Effect::Starlight:
        {
            auto cell = unsigned(9187 * point.x + 19183 * point.y);
            double shifted = progress + Random(cell) * 3.0;
            auto seed = cell * 7919U + unsigned(shifted) * 104729U;
            double pulse = Fract(shifted);
            level = Random(seed) < width ? std::pow(std::sin(Tau * pulse * 0.5), 4.0) : 0.0;
            blend = Random(seed ^ 0x17639U);
            if(level < 0.01) return std::nullopt;
            break;
        }
        case Effect::Fire:
        {
            double coordinate = progress * 6.0 + point.y * 2.5;
            auto seed = unsigned(point.x * 32) * 137U + unsigned(coordinate) * 601U;
            double noise = Random(seed) + (Random(seed + 601U) - Random(seed)) * Fract(coordinate);
            blend = std::clamp(noise * (0.65 + 0.35 * point.y), 0.0, 1.0);
            level = (0.18 + 0.82 * blend) * (0.55 + 0.45 * point.y);
            break;
        }
        case Effect::Static:
            break;
        case Effect::AudioMeter:
            level = inputs.meter <= 0.0 ? 0.03 : (axis <= inputs.meter ? 1.0 : 0.06);
            blend = axis;
            break;
        case Effect::Reactive:
        case Effect::Ripple:
            level = 0.0;
            for(const auto& trigger : inputs.presses)
            {
                double age = double(trigger.age) / pattern.period;
                if(age >= 1.0) continue;
                if(pattern.effect == Effect::Reactive)
                {
                    if(point.key && point.key == trigger.key) level = std::max(level, 1.0 - age);
                    continue;
                }
                for(const auto& origin : layer.keyOrigins)
                {
                    if(origin.key != trigger.key) continue;
                    double distance = std::hypot(point.x - origin.x, (point.y - origin.y) * 0.35);
                    double ring = std::abs(distance - age * 1.1);
                    double stroke = std::max(0.0, 1.0 - ring / (0.04 + width * 0.2));
                    level = std::max(level, stroke * (1.0 - age));
                }
            }
            if(level <= 0.0) return std::nullopt;
            blend = 1.0 - level;
            break;
        case Effect::Ambient:
        {
            size_t region = 0;
            if(point.x < 0.33) region = 1;
            else if(point.x > 0.66) region = 2;
            else if(point.y < 0.33) region = 3;
            else if(point.y > 0.66) region = 4;
            auto color = inputs.ambient[region];
            return BlendColor(color, color, 0.0, brightness * pattern.level / 100.0);
        }
        default:
            return std::nullopt;
    }
    auto color = pattern.color;
    auto secondary = pattern.secondary;
    if(pattern.rainbow || pattern.effect == Effect::Spectrum)
    {
        auto hue = QColor::fromHsvF(phase, 0.85, 1.0);
        color = secondary = ToRGBColor(hue.red(), hue.green(), hue.blue());
    }
    return BlendColor(color, secondary, blend, level * brightness * pattern.level / 100.0);
}

void Render(Pixels& pixels, const Scene& scene, const std::vector<Layer>& layers,
            std::int64_t elapsed, double master, double audio, const Inputs& inputs, bool seekToEnd)
{
    std::fill(pixels.begin(), pixels.end(), std::nullopt);
    const int time = seekToEnd ? scene.duration : Playhead(scene, elapsed);
    for(const auto& layer : layers)
    {
        const auto& track = scene.tracks[layer.track];
        double brightness = track.audio ? audio : master;
        if(track.pattern.effect == Effect::Keyframes)
        {
            auto color = Sample(track, time, brightness);
            for(auto led : layer.leds) pixels[led] = color;
        }
        else
        {
            for(size_t i = 0; i < layer.leds.size(); ++i)
            {
                auto color = SamplePattern(track.pattern, layer.positions[i], layer,
                                           scene.loop ? elapsed : time, brightness, inputs);
                auto& pixel = pixels[layer.leds[i]];
                if(color) pixel = color;
                else if(!pixel) pixel = 0;
            }
        }
    }
}

int Playhead(const Scene& scene, std::int64_t elapsed)
{
    elapsed = std::max(std::int64_t(0), elapsed);
    return scene.loop ? int(elapsed % scene.duration) : int(std::min(elapsed, std::int64_t(scene.duration)));
}

bool SetFrame(Track& track, Frame frame, int previousTime)
{
    auto& frames = track.frames;
    auto at = [&](int time)
    {
        return std::lower_bound(frames.begin(), frames.end(), time,
                                [](const Frame& value, int ms) { return value.time < ms; });
    };
    auto old = at(previousTime);
    if(old != frames.end() && old->time == previousTime)
    {
        frames.erase(old);
    }
    auto found = at(frame.time);
    if(found != frames.end() && found->time == frame.time)
    {
        *found = frame;
        return true;
    }
    if(frames.size() >= MaxFrames)
    {
        return false;
    }
    frames.insert(found, frame);
    return true;
}

bool NeedsAudio(const Scene& scene)
{
    return std::any_of(scene.tracks.begin(), scene.tracks.end(), [](const Track& track)
    {
        return HasTrack(track) && (track.audio || track.pattern.effect == Effect::AudioMeter);
    });
}

bool HasTrack(const Track& track)
{
    return !track.muted && (track.pattern.effect != Effect::Keyframes || !track.frames.empty());
}

bool UsesEffect(const Scene& scene, Effect effect)
{
    return std::any_of(scene.tracks.begin(), scene.tracks.end(), [=](const Track& track)
    {
        return HasTrack(track) && track.pattern.effect == effect;
    });
}

Pattern Preset(Effect effect)
{
    Pattern pattern;
    pattern.effect = effect;
    switch(effect)
    {
        case Effect::Wave:
        case Effect::Wheel:
            pattern.rainbow = true;
            break;
        case Effect::Breathing:
            pattern.period = 3000;
            break;
        case Effect::Starlight:
            pattern.period = 1600;
            pattern.color = ToRGBColor(100, 147, 255);
            pattern.secondary = ToRGBColor(240, 219, 255);
            break;
        case Effect::Fire:
            pattern.period = 1200;
            pattern.color = ToRGBColor(228, 22, 4);
            pattern.secondary = ToRGBColor(255, 187, 45);
            break;
        case Effect::AudioMeter:
            pattern.color = ToRGBColor(32, 211, 128);
            pattern.secondary = ToRGBColor(255, 50, 80);
            break;
        case Effect::Reactive:
        case Effect::Ripple:
            pattern.period = 700;
            break;
        default:
            break;
    }
    return pattern;
}

std::array<bool, 256> KeyboardKeys()
{
    static const auto keys = []()
    {
        std::array<bool, 256> enabled{};
        for(int code = VK_BACK; code <= VK_CAPITAL; ++code) enabled[code] = true;
        enabled[VK_ESCAPE] = true;
        for(int code = VK_SPACE; code <= VK_APPS; ++code) enabled[code] = true;
        for(int code = VK_NUMPAD0; code <= VK_F24; ++code) enabled[code] = true;
        for(int code = VK_NUMLOCK; code <= VK_SCROLL; ++code) enabled[code] = true;
        for(int code = VK_LSHIFT; code <= VK_RMENU; ++code) enabled[code] = true;
        for(int code = VK_OEM_1; code <= VK_OEM_3; ++code) enabled[code] = true;
        for(int code = VK_OEM_4; code <= VK_OEM_8; ++code) enabled[code] = true;
        enabled[VK_OEM_102] = true;
        return enabled;
    }();
    return keys;
}

Scene StarterScene()
{
    Scene scene;
    scene.name = "机箱与键盘接力";
    auto make = [](const char* name, Group group, RGBColor color, int first, int second)
    {
        Track track;
        track.name = name;
        track.target.group = group;
        track.frames = {{0, color, first}, {1000, color, first}, {1750, color, second},
                        {3000, color, second}, {3750, color, first}};
        return track;
    };
    scene.tracks = {make("机箱", Group::Case, ToRGBColor(102, 204, 255), 100, 0),
                    make("键盘", Group::Keyboard, ToRGBColor(173, 113, 255), 0, 100)};
    return scene;
}

nlohmann::json Encode(const Scene& scene)
{
    Json tracks = Json::array();
    for(const auto& track : scene.tracks)
    {
        Json frames = Json::array();
        for(const auto& frame : track.frames)
        {
            frames.push_back({{"ms", frame.time}, {"rgb", frame.color}, {"level", frame.level}, {"curve", int(frame.curve)}});
        }
        const auto& target = track.target;
        const auto& pattern = track.pattern;
        tracks.push_back({{"name", track.name}, {"muted", track.muted}, {"audio", track.audio}, {"frames", frames},
                          {"pattern", {{"effect", int(pattern.effect)}, {"color", pattern.color}, {"secondary", pattern.secondary},
                                       {"period", pattern.period}, {"level", pattern.level}, {"width", pattern.width},
                                       {"direction", int(pattern.direction)}, {"rainbow", pattern.rainbow}}},
                          {"target", {{"scope", int(target.scope)}, {"group", int(target.group)},
                                      {"device", target.device}, {"zone", target.zone},
                                      {"segment", target.segment}, {"pixels", target.pixels}}}});
    }
    return {{"version", 1}, {"name", scene.name}, {"duration_ms", scene.duration}, {"loop", scene.loop}, {"tracks", tracks}};
}

std::optional<Scene> Decode(const nlohmann::json& value)
{
    const auto& version = Field(value, "version");
    const auto& tracks = Field(value, "tracks");
    if(!version.is_number_integer() || version != 1 || !tracks.is_array() || tracks.size() > MaxTracks)
    {
        return std::nullopt;
    }
    Scene scene;
    scene.name = String(value, "name");
    if(scene.name.empty())
    {
        scene.name = "未命名灯效";
    }
    scene.duration = Bounded(Field(value, "duration_ms"), MinDuration, MaxDuration, 4000);
    scene.loop = Boolean(value, "loop", true);
    for(const auto& data : tracks)
    {
        const auto& selection = Field(data, "target");
        const auto& frames = Field(data, "frames");
        const auto& pixels = Field(selection, "pixels");
        int scope = Bounded(Field(selection, "scope"), -1, int(Scope::Pixels) + 1, -1);
        if(scope < 0 || scope > int(Scope::Pixels) || !frames.is_array() || frames.size() > MaxFrames)
        {
            return std::nullopt;
        }
        Track track;
        track.name = String(data, "name");
        track.muted = Boolean(data, "muted", false);
        track.audio = Boolean(data, "audio", false);
        const auto& pattern = Field(data, "pattern");
        auto effect = Effect(Bounded(Field(pattern, "effect"), 0, int(Effect::Ambient), 0));
        track.pattern = Preset(effect);
        track.pattern.color = RGBColor(Bounded(Field(pattern, "color"), 0, 0xffffff, int(track.pattern.color)));
        track.pattern.secondary = RGBColor(Bounded(Field(pattern, "secondary"), 0, 0xffffff, int(track.pattern.secondary)));
        track.pattern.period = Bounded(Field(pattern, "period"), 100, MaxDuration, track.pattern.period);
        track.pattern.level = Bounded(Field(pattern, "level"), 0, 100, 100);
        track.pattern.width = Bounded(Field(pattern, "width"), 1, 100, 40);
        track.pattern.direction = Direction(Bounded(Field(pattern, "direction"), 0, 3, 0));
        track.pattern.rainbow = Boolean(pattern, "rainbow", track.pattern.rainbow);
        track.target.scope = Scope(scope);
        track.target.group = Group(Bounded(Field(selection, "group"), 0, 2, 0));
        track.target.device = String(selection, "device");
        track.target.zone = String(selection, "zone");
        track.target.segment = String(selection, "segment");
        if(track.target.scope == Scope::Pixels)
        {
            if(!pixels.is_array() || pixels.size() > 65536)
            {
                return std::nullopt;
            }
            for(const auto& pixel : pixels)
            {
                int offset = Bounded(pixel, -1, 65536, -1);
                if(offset >= 0 && offset < 65536)
                {
                    track.target.pixels.push_back(unsigned(offset));
                }
            }
            auto& selected = track.target.pixels;
            std::sort(selected.begin(), selected.end());
            selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
        }
        for(const auto& frame : frames)
        {
            SetFrame(track, {Bounded(Field(frame, "ms"), 0, scene.duration, 0),
                             RGBColor(Bounded(Field(frame, "rgb"), 0, 0xffffff, 0xffcc66)),
                             Bounded(Field(frame, "level"), 0, 100, 100),
                             Curve(Bounded(Field(frame, "curve"), 0, 2, 1))});
        }
        scene.tracks.push_back(std::move(track));
    }
    return scene;
}
}
