#include "utils.hpp"
#include <cstdlib>
#include <ctime>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>

bool parseDecimal(const std::string &text, unsigned int maximum,
                  unsigned int &value)
{
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos)
        return false;
    const unsigned long result = std::strtoul(text.c_str(), NULL, 10);
    if (result > maximum)
        return false;
    value = static_cast<unsigned int>(result);
    return true;
}

long nowMs()
{
    const int fd = open("/proc/uptime", O_RDONLY);
    if (fd < 0)
        throw std::runtime_error("Cannot open /proc/uptime");
    char data[64];
    const ssize_t count = read(fd, data, sizeof(data) - 1);
    close(fd);
    if (count <= 0)
        throw std::runtime_error("Cannot read /proc/uptime");
    data[count] = '\0';
    long seconds;
    int hundredths;
    if (std::sscanf(data, "%ld.%2d", &seconds, &hundredths) != 2)
        throw std::runtime_error("Invalid /proc/uptime");
    return seconds * 1000 + hundredths * 10;
}

std::string httpDate()
{
    const std::time_t now = std::time(NULL);
    const std::tm *utc = std::gmtime(&now);
    char date[32];
    if (!utc || !std::strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT", utc))
        return "";
    return date;
}
