#pragma once

#include <cstddef>
#include <ctime>
#include <string>
#include <sys/types.h>
#include "ServerConfig.hpp"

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
    ServerConfig    serverConfig;
    bool            childReaped;
    bool            timedOut;
    bool            failed;
    bool            outputTooLarge;

    CGIJob();
    void progress(std::time_t now);
};
