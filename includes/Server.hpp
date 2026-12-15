#pragma once

#include "libs.hpp"
#include "CGIJob.hpp"
#include "Client.hpp"
#include "Config.hpp"
#include "Listener.hpp"
#include "Locations.hpp"
#include "Request.hpp"
#include "Response.hpp"
#include <ctime>
#include <string>
#include <sys/types.h>

class Server
{
private:
    std::vector<int>            _server_fds;
    std::vector<Client>         _clients;
    std::map<int, Request>       _requests;
    std::map<int, CGIJob>        _cgiJobs;
    std::map<int, int>           _cgiPipeOwners;
    std::map<int, std::time_t>   _drainingClients;
    std::vector<struct pollfd>  _pollfds;
    std::vector<int>            _removeClients;
    std::vector<int>            _removePollFds;
    Config                      _config;
    std::vector<Listener>       _listeners;
public:
    Server(const Config& config);
    ~Server();

    bool        init();
    void        acceptClient(int fd);
    void        run();
    void        shut_down();
    Client*     getClientById(int fd);

private:
    Listener* FindListener(int port);
    bool isServerFd(int fd);
    Locations findLocation(const ServerConfig &config, const std::string &path,
                           const std::string &method) const;
    void handleRead(Client &client);
    void handleWrite(Client &client);
    void removeClients();
    void enablePollOut();
    void disablePollOut(int fd);
    void disablePollIn(int fd);
    bool isCgiPipeFd(int fd) const;
    void registerCgiJob(int clientFd, CGIJob &job);
    void handleCgiPipe(int fd, short revents);
    void processCgiJobs();
    void processCgiTimeouts();
    void cleanupCgiJob(int clientFd, bool terminate);
    void removePollFd(int fd);
    void queuePollFdRemoval(int fd);
    void applyPollFdRemovals();
    void queueResponse(Client &client, Response &response);
    int pollTimeoutMs() const;
};
