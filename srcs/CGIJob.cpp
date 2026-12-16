#include "CGIJob.hpp"


CGIJob::CGIJob()
    : pid(-1), stdinFd(-1), stdoutFd(-1), requestBody(), bytesSent(0),
      output(), deadlineMs(0), hardDeadlineMs(0), idleMs(0), waitStatus(0), childReaped(false),
      timedOut(false), failed(false), outputTooLarge(false) {}
      
void CGIJob::progress(std::time_t now)
{
    deadlineMs = now + idleMs;
    if (deadlineMs > hardDeadlineMs)
        deadlineMs = hardDeadlineMs;
}
