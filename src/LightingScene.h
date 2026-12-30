#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>
#include "RGBControllerInterface.h"

namespace Lighting
{
constexpr int MinDuration = 250;
constexpr int MaxDuration = 60000;
constexpr int MaxScenes = 32;
constexpr int MaxTracks = 64;
constexpr int MaxFrames = 256;
constexpr int MinPlaybackSpeed = 25;
constexpr int NormalPlaybackSpeed = 100;
constexpr int MaxPlaybackSpeed = 400;

class PlaybackClock
{
public:
    void Reset(std::int64_t now, std::int64_t position = 0)
    {
        anchor = now;
        scaledPosition = position * NormalPlaybackSpeed;
    }

    void SetSpeed(int percent, std::int64_t now)
    {
        scaledPosition += (now - anchor) * speed;
        anchor = now;
        speed = percent;
    }

    std::int64_t Position(std::int64_t now) const
    {
        return (scaledPosition + (now - anchor) * speed) / NormalPlaybackSpeed;
    }

private:
    std::int64_t anchor = 0;
    // Store hundredths of a millisecond so dragging the speed control never drops time.
    std::int64_t scaledPosition = 0;
    int speed = NormalPlaybackSpeed;
};

enum class Group { Case, Keyboard, Other };
enum class Scope { Group, Device, Zone, Segment, Pixels };
enum class Curve { Linear, Smooth, Hold };
enum class Effect { Keyframes, Wave, Breathing, Spectrum, Starlight, Fire, Wheel, Static, AudioMeter, Reactive, Ripple, Ambient };
enum class Direction { Right, Left, Down, Up };

struct Pattern
{
    Effect effect = Effect::Keyframes;
    RGBColor color = ToRGBColor(102, 204, 255);
    RGBColor secondary = ToRGBColor(173, 113, 255);
    int period = 2400;
    int level = 100;
    int width = 40;
    Direction direction = Direction::Right;
    bool rainbow = false;
};

struct Target
{
    Scope scope = Scope::Group;
    Group group = Group::Case;
    std::string device;
    std::string zone;
    std::string segment;
    std::vector<unsigned int> pixels;
};

struct Frame
{
    int time = 0;
    RGBColor color = ToRGBColor(102, 204, 255);
    int level = 100;
    Curve curve = Curve::Smooth;
};

struct Track
{
    std::string name;
    Target target;
    bool muted = false;
    bool audio = false;
    std::vector<Frame> frames;
    Pattern pattern;
};

struct Scene
{
    std::string name;
    int duration = 4000;
    bool loop = true;
    std::vector<Track> tracks;
};

struct Segment
{
    std::string key;
    std::string name;
    unsigned int start = 0;
    unsigned int count = 0;
};

struct Zone
{
    std::string key;
    std::string name;
    unsigned int start = 0;
    unsigned int count = 0;
    matrix_map_type matrix;
    std::vector<Segment> segments;
};

struct Device
{
    Group group = Group::Other;
    std::string key;
    std::string name;
    std::vector<std::string> leds;
    std::vector<Zone> zones;
    bool direct = false;
};

struct Layer
{
    size_t track;
    std::vector<unsigned int> leds;
    struct Position
    {
        double x;
        double y;
        int key;
    };
    std::vector<Position> positions;
    bool matrix = false;
    std::vector<Position> keyOrigins;
};

using Pixels = std::vector<std::optional<RGBColor>>;

struct Inputs
{
    struct Press
    {
        int key;
        int age;
    };
    std::vector<Press> presses;
    std::array<RGBColor, 5> ambient{};
    double meter = 0.0;
};

std::vector<Device> DescribeDevices(const std::vector<RGBControllerInterface*>& controllers);
std::vector<unsigned int> Resolve(const Target& target, const Device& device);
std::vector<Layer> Compile(const Scene& scene, const Device& device);
void Render(Pixels& pixels, const Scene& scene, const std::vector<Layer>& layers,
            std::int64_t elapsed, double master, double audio, const Inputs& inputs = {}, bool seekToEnd = false);
RGBColor Sample(const Track& track, int time, double brightness = 1.0);
std::optional<RGBColor> SamplePattern(const Pattern& pattern, const Layer::Position& point,
                                     const Layer& layer, std::int64_t time, double brightness, const Inputs& inputs);
int Playhead(const Scene& scene, std::int64_t elapsed);
bool SetFrame(Track& track, Frame frame, int previousTime = -1);
bool NeedsAudio(const Scene& scene);
bool HasTrack(const Track& track);
bool UsesEffect(const Scene& scene, Effect effect);
std::array<bool, 256> KeyboardKeys();
Pattern Preset(Effect effect);
Scene StarterScene();
nlohmann::json Encode(const Scene& scene);
std::optional<Scene> Decode(const nlohmann::json& value);
}
