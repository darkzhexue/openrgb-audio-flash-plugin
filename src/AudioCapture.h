/*---------------------------------------------------------*\
| AudioCapture.h                                            |
|                                                           |
|   WASAPI capture with selectable audio source:            |
|     - default playback loopback (what you hear)           |
|     - any playback endpoint loopback                      |
|     - any capture endpoint (microphone / line-in)         |
|     - a single application's audio (process loopback)     |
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
#include <vector>

/*---------------------------------------------------------*\
| One selectable capture source.                             |
| kind: 0 = render loopback (what you hear)                  |
|       1 = capture device (microphone / line-in)            |
|       2 = application (process loopback, app_pid valid)    |
\*---------------------------------------------------------*/
struct AudioSourceInfo
{
    int          kind = 0;
    std::string  name;
    std::string  id;            /* WMDevice id (kind 0/1); "appname:<exe>" (kind 2) */
    unsigned int app_pid = 0;   /* process id (kind 2)                               */
    bool         is_default = false;
};

class AudioCapture
{
public:
    AudioCapture();
    ~AudioCapture();

    /*-----------------------------------------------------*\
    | Start/stop capture. Safe to call repeatedly. An empty  |
    | source id means "follow the default playback device".  |
    \*-----------------------------------------------------*/
    void            Start();
    void            Stop();

    /*-----------------------------------------------------*\
    | Select the capture source. Takes effect immediately    |
    | (capture restarts). Empty id = default playback device.|
    | Application sources: "appname:<exe>" (persistent,       |
    | re-binds to the current process automatically) or the  |
    | legacy "app:<pid>".                                    |
    \*-----------------------------------------------------*/
    void            SetSourceId(const std::string& id);
    std::string     GetSourceId();

    /*-----------------------------------------------------*\
    | Force the capture thread to re-open / re-resolve the   |
    | current source (used by the "刷新" button).            |
    \*-----------------------------------------------------*/
    void            Refresh();

    /*-----------------------------------------------------*\
    | Enumerate: render/capture endpoints + running apps     |
    | that currently have audio sessions.                    |
    \*-----------------------------------------------------*/
    static std::vector<AudioSourceInfo> ListSources();

    /*-----------------------------------------------------*\
    | Leaf exe name for a process id (e.g. "cloudmusic.exe") |
    \*-----------------------------------------------------*/
    static std::string GetProcessNameUtf8(unsigned int pid);

    /*-----------------------------------------------------*\
    | Latest RMS loudness (linear 0..~1) and current source  |
    | name (for the status label).                           |
    \*-----------------------------------------------------*/
    float           GetRms();
    std::string     GetDeviceName();

private:
    void            ThreadMain();

    std::thread         worker;
    std::atomic<bool>   running{false};

    std::mutex          src_mutex;
    std::string         source_id;      /* empty = follow default playback */
    unsigned int        restart_gen = 0;

    std::mutex          dev_mutex;
    std::string         device_name;

    std::mutex          rms_mutex;
    float               latest_rms = 0.0f;
};
