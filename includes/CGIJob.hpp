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
    int             waitStatus;
    bool            childReaped;
    bool            timedOut;
    bool            failed;
    bool            outputTooLarge;

    CGIJob()
        : pid(-1), stdinFd(-1), stdoutFd(-1), requestBody(), bytesSent(0),
          output(), deadlineMs(0), waitStatus(0), childReaped(false),
          timedOut(false), failed(false), outputTooLarge(false)
    {
    }
};
