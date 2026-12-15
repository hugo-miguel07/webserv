#pragma once

#include <sys/types.h>
#include <vector>

void closeFd(int &fd);
void closeSocketPair(int *fds);
bool createSocketPair(int *fds);
pid_t startProcess(char **arguments, char **environment, int inputFd,
                   int outputFd, bool &execFailed);
int waitChild(pid_t &pid);
void stopChild(pid_t &pid);

class ProcessTimer
{
public:
    ProcessTimer(int milliseconds, const std::vector<int> &fdsToClose);
    ~ProcessTimer();
    int getFd() const;

private:
    ProcessTimer(const ProcessTimer &);
    ProcessTimer &operator=(const ProcessTimer &);
    pid_t _pid;
    int _fd;
};
