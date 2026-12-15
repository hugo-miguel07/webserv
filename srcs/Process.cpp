#include "Process.hpp"
#include <fcntl.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

void closeFd(int &fd)
{
    if (fd >= 0)
        close(fd);
    fd = -1;
}

void closeSocketPair(int *fds)
{
    closeFd(fds[0]);
    closeFd(fds[1]);
}

bool createSocketPair(int *fds)
{
    fds[0] = -1;
    fds[1] = -1;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
        return false;
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) < 0
        || fcntl(fds[1], F_SETFD, FD_CLOEXEC) < 0)
    {
        closeSocketPair(fds);
        return false;
    }
    return true;
}

static void waitForParent()
{
    for (;;)
        select(0, NULL, NULL, NULL, NULL);
}

void stopChild(pid_t &pid)
{
    if (pid <= 0)
        return;
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    pid = -1;
}

pid_t startProcess(char **arguments, char **environment, int inputFd,
                   int outputFd, bool &execFailed)
{
    execFailed = false;
    int errors[2];
    if (!createSocketPair(errors))
        return -1;
    signal(SIGPIPE, SIG_IGN);
    pid_t pid = fork();
    if (pid == 0)
    {
        closeFd(errors[0]);
        const bool inputReady = inputFd < 0 || dup2(inputFd, STDIN_FILENO) >= 0;
        const bool outputReady = outputFd < 0 || dup2(outputFd, STDOUT_FILENO) >= 0;
        if (inputReady && outputReady)
            execve(arguments[0], arguments, environment);
        const char failed = 'E';
        write(errors[1], &failed, 1);
        closeFd(errors[1]);
        waitForParent();
    }
    closeFd(errors[1]);
    if (pid < 0)
    {
        closeFd(errors[0]);
        return -1;
    }
    char failed;
    const ssize_t received = read(errors[0], &failed, 1);
    closeFd(errors[0]);
    if (received == 0)
        return pid;
    execFailed = received > 0;
    stopChild(pid);
    return -1;
}

int waitChild(pid_t &pid)
{
    if (pid <= 0)
        return -1;
    int status = 0;
    const pid_t result = waitpid(pid, &status, 0);
    pid = -1;
    if (result < 0)
        return -1;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    return 1;
}

ProcessTimer::ProcessTimer(int milliseconds, const std::vector<int> &fdsToClose)
    : _pid(-1), _fd(-1)
{
    int channel[2];
    if (!createSocketPair(channel))
        return;
    signal(SIGPIPE, SIG_IGN);
    _pid = fork();
    if (_pid == 0)
    {
        closeFd(channel[0]);
        for (size_t i = 0; i < fdsToClose.size(); ++i)
            close(fdsToClose[i]);
        struct timeval remaining;
        remaining.tv_sec = milliseconds / 1000;
        remaining.tv_usec = (milliseconds % 1000) * 1000;
        select(0, NULL, NULL, NULL, &remaining);
        const char expired = 'T';
        write(channel[1], &expired, 1);
        closeFd(channel[1]);
        waitForParent();
    }
    closeFd(channel[1]);
    if (_pid < 0)
        closeFd(channel[0]);
    _fd = channel[0];
}

ProcessTimer::~ProcessTimer()
{
    stopChild(_pid);
    closeFd(_fd);
}

int ProcessTimer::getFd() const
{
    return _fd;
}
