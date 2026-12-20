/*---------------------------------------------------------*\
| AudioCapture.h                                            |
|                                                           |
|   WASAPI loopback capture of the default playback device  |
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

class AudioCapture
{
public:
    AudioCapture();
    ~AudioCapture();

    /*-----------------------------------------------------*\
    | Start/stop capture on the current default playback    |
    | device. Safe to call repeatedly; restarts when the    |
    | default device changed.                               |
    \*-----------------------------------------------------*/
    void            Start();
    void            Stop();

    /*-----------------------------------------------------*\
    | Latest RMS loudness (linear 0..~1) and device name    |
    \*-----------------------------------------------------*/
    float           GetRms();
    std::string     GetDeviceName();

private:
    void            ThreadMain();
    bool            OpenDefaultDevice(std::string& name_out);
    void            CloseDevice();

    std::thread         worker;
    std::atomic<bool>   running{false};

    std::mutex          dev_mutex;
    std::string         device_name;

    std::mutex          rms_mutex;
    float               latest_rms = 0.0f;
};
