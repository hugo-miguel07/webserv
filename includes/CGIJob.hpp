#pragma once

#include <cstddef>
#include <ctime>
#include <string>
#include <sys/types.h>

struct CGIJob
{
    pid_t           pid;
    int             stdinFd;
    int             stdoutFd;
    std::string     requestBody;
    std::size_t     bytesSent;
    std::string     output;
    std::time_t     deadlineMs;
    std::time_t     hardDeadlineMs;
    int             idleMs;
    int             waitStatus;
    bool            childReaped;
    bool            timedOut;
    bool            failed;
    bool            outputTooLarge;

    void progress(std::time_t now)
    {
        deadlineMs = now + idleMs;
        if (deadlineMs > hardDeadlineMs)
            deadlineMs = hardDeadlineMs;
    }

    CGIJob()
        : pid(-1), stdinFd(-1), stdoutFd(-1), requestBody(), bytesSent(0),
          output(), deadlineMs(0), hardDeadlineMs(0), idleMs(0), waitStatus(0), childReaped(false),
          timedOut(false), failed(false), outputTooLarge(false)
    {
    }
};
