#include "utils.hpp"
#include "Server.hpp"
#include "Client.hpp"
#include "Request.hpp"
#include "StaticHandler.hpp"
#include "UploadHandler.hpp"
#include "DeleteHandler.hpp"
#include "RedirectHandler.hpp"
#include "CGIHandler.hpp"
#include <algorithm>

Server::Server(const Config &config) : _config(config) {}

Server::~Server() { this->shut_down(); }

bool Server::init()
{
    const std::vector<ServerConfig>& servers = _config.getServers();
    for (std::vector<ServerConfig>::const_iterator it = servers.begin(); it != servers.end(); ++it)
    {
        Listener * listener = FindListener(it->getPort());
        if (listener)
        {
            listener->configs.push_back(*it);
            continue;
        }
        int server_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (server_fd == -1)
            throw(std::runtime_error("Error on socket()"));
        if (fcntl(server_fd, F_SETFL, O_NONBLOCK) == -1)
        {
            close(server_fd);
            throw(std::runtime_error("Error on fnctl()"));
        }
        sockaddr_in address;
        address.sin_family = AF_INET;
        address.sin_port = htons(it->getPort());
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(server_fd, reinterpret_cast<struct sockaddr *>(&address), sizeof(address)) == -1)
        {
            close(server_fd);
            throw(std::runtime_error("Error on bind()"));
        }
        if (listen(server_fd, SOMAXCONN) == -1)
        {
            close(server_fd);
            throw(std::runtime_error("Error on listen()"));
        }
        Listener newListener;
        newListener.port = it->getPort();
        newListener.fd = server_fd;
        newListener.configs.push_back(*it);
        _listeners.push_back(newListener);
        _server_fds.push_back(server_fd);

        struct pollfd pfd;
        pfd.fd = server_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        _pollfds.push_back(pfd);
        std::cout << "Server initialized on port: " << it->getPort() << std::endl;
    }
    return (true);
}

bool Server::isServerFd(int fd)
{
    for (std::vector<int>::iterator it = _server_fds.begin(); it != _server_fds.end(); ++it)
        if (*it == fd)
            return true;
    return false;
}

Locations Server::findLocation(const ServerConfig &config, const std::string &path, const std::string &method) const
{
    return config.findLocation(path, method);
}

void Server::enablePollOut()
{
    for (size_t i = 0; i < _pollfds.size(); i++)
    {
        if (isServerFd(_pollfds[i].fd))
            continue;
        std::map<int, int>::const_iterator owner =
            _cgiPipeOwners.find(_pollfds[i].fd);
        if (owner != _cgiPipeOwners.end())
        {
            std::map<int, CGIJob>::const_iterator job =
                _cgiJobs.find(owner->second);
            if (job != _cgiJobs.end())
                _pollfds[i].events = job->second.stdinFd == _pollfds[i].fd
                    ? POLLOUT : POLLIN;
            else
                _pollfds[i].events = 0;
            continue;
        }
        Client *client = getClientById(_pollfds[i].fd);
        if (client && client->getResponseReady())
            _pollfds[i].events |= POLLOUT;
        else
            _pollfds[i].events = POLLIN;
    }
}

bool Server::isCgiPipeFd(int fd) const
{
    return (_cgiPipeOwners.find(fd) != _cgiPipeOwners.end());
}

int Server::pollTimeoutMs() const
{
    int timeout = _drainingClients.empty() ? -1 : 1000;
    if (_cgiJobs.empty())
        return timeout;
    const std::time_t now = nowMs();
    if (timeout < 0 || timeout > 100)
        timeout = 100;
    for (std::map<int, CGIJob>::const_iterator it = _cgiJobs.begin();
         it != _cgiJobs.end(); ++it)
    {
        const std::time_t remaining = it->second.deadlineMs - now;
        const int cgiTimeout = remaining <= 0 ? 0
            : remaining > 2147483647 ? 2147483647
            : static_cast<int>(remaining);
        if (timeout < 0 || cgiTimeout < timeout)
            timeout = cgiTimeout;
    }
    return (timeout);
}

void Server::run()
{
    while (g_running)
    {
        const std::time_t now = std::time(NULL);
        for (std::map<int, std::time_t>::const_iterator it = _drainingClients.begin();
             it != _drainingClients.end(); ++it)
            if (it->second != 0 && it->second <= now)
                _removeClients.push_back(it->first);
        Server::removeClients();
        Server::processCgiTimeouts();
        Server::processCgiJobs();
        Server::applyPollFdRemovals();
        Server::enablePollOut();
        int ret = poll(&_pollfds[0], _pollfds.size(), pollTimeoutMs());
        if (ret == -1)
        {
            if (g_running)
                throw (std::runtime_error("Error on poll()"));
            else
                throw (std::runtime_error("Process finished by SIGINT"));
            break;
        }

        size_t size = _pollfds.size();
        for (size_t i = 0; i < size; i++)
        {
            const int fd = _pollfds[i].fd;
            const short revents = _pollfds[i].revents;
            if (isServerFd(fd) && (revents & POLLIN))
            {
                Server::acceptClient(fd);
            }
            else if (isCgiPipeFd(fd))
            {
                Server::handleCgiPipe(fd, revents);
            }
            else
            {
                Client *client = getClientById(fd);
                if (!client)
                    continue;
                if (revents & POLLIN)
                    Server::handleRead(*client);
                if (revents & POLLOUT)
                    Server::handleWrite(*client);
            }
        }
        Server::removeClients();
        Server::processCgiTimeouts();
        Server::processCgiJobs();
        Server::applyPollFdRemovals();
    }
}

void Server::removeClients()
{
    if (_removeClients.empty())
        return ;
    for(std::vector<int>::iterator remove_it = _removeClients.begin(); remove_it != _removeClients.end(); ++remove_it)
    {
        for(std::vector<Client>::iterator it = _clients.begin(); it != _clients.end(); ++it)
            if (it->getFd() == *remove_it)
            {
                cleanupCgiJob(it->getFd(), true);
                close(it->getFd());
                _requests.erase(it->getFd());
                _drainingClients.erase(it->getFd());
                if (&(*it) != &_clients.back())
                    it->swap(_clients.back());
                _clients.pop_back();
                break;
            }
        for(std::vector<struct pollfd>::iterator it = _pollfds.begin(); it != _pollfds.end(); ++it)
            if (it->fd == *remove_it)
            {
                _pollfds.erase(it);
                break;
            }
    }
    _removeClients.clear();
}

void Server::registerCgiJob(int clientFd, CGIJob &job)
{
    if (job.stdinFd >= 0)
    {
        _cgiPipeOwners[job.stdinFd] = clientFd;
        struct pollfd pfd;
        pfd.fd = job.stdinFd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        _pollfds.push_back(pfd);
    }

    _cgiPipeOwners[job.stdoutFd] = clientFd;
    struct pollfd pfd;
    pfd.fd = job.stdoutFd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    _pollfds.push_back(pfd);
}

void Server::queuePollFdRemoval(int fd)
{
    if (fd < 0)
        return;
    if (std::find(_removePollFds.begin(), _removePollFds.end(), fd)
        == _removePollFds.end())
        _removePollFds.push_back(fd);
}

void Server::removePollFd(int fd)
{
    for (std::vector<struct pollfd>::iterator it = _pollfds.begin();
         it != _pollfds.end(); ++it)
    {
        if (it->fd == fd)
        {
            _pollfds.erase(it);
            return;
        }
    }
}

void Server::applyPollFdRemovals()
{
    for (std::vector<int>::iterator it = _removePollFds.begin();
         it != _removePollFds.end(); ++it)
        removePollFd(*it);
    _removePollFds.clear();
}

void Server::cleanupCgiJob(int clientFd, bool terminate)
{
    std::map<int, CGIJob>::iterator it = _cgiJobs.find(clientFd);
    if (it == _cgiJobs.end())
        return;

    CGIJob &job = it->second;
    const int stdinFd = job.stdinFd;
    const int stdoutFd = job.stdoutFd;
    CGIHandler handler;
    if (terminate || !job.childReaped)
        handler.abort(job);
    else
    {
        if (job.stdinFd >= 0)
            close(job.stdinFd);
        if (job.stdoutFd >= 0)
            close(job.stdoutFd);
        job.stdinFd = -1;
        job.stdoutFd = -1;
    }

    if (stdinFd >= 0)
    {
        _cgiPipeOwners.erase(stdinFd);
        removePollFd(stdinFd);
    }
    if (stdoutFd >= 0)
    {
        _cgiPipeOwners.erase(stdoutFd);
        removePollFd(stdoutFd);
    }
    _cgiJobs.erase(it);
}

void Server::handleCgiPipe(int fd, short revents)
{
    std::map<int, int>::iterator owner = _cgiPipeOwners.find(fd);
    if (owner == _cgiPipeOwners.end())
    {
        queuePollFdRemoval(fd);
        return;
    }

    std::map<int, CGIJob>::iterator it = _cgiJobs.find(owner->second);
    if (it == _cgiJobs.end())
    {
        _cgiPipeOwners.erase(owner);
        queuePollFdRemoval(fd);
        return;
    }

    CGIJob &job = it->second;
    CGIHandler handler;
    if (fd == job.stdinFd)
    {
        if (revents & (POLLERR | POLLHUP | POLLNVAL))
        {
            job.failed = true;
            close(job.stdinFd);
            job.stdinFd = -1;
        }
        else if (revents & POLLOUT)
            handler.writeInput(job);

        if (job.stdinFd < 0)
        {
            _cgiPipeOwners.erase(fd);
            queuePollFdRemoval(fd);
        }
    }
    else if (fd == job.stdoutFd)
    {
        if (revents & (POLLERR | POLLNVAL))
        {
            job.failed = true;
            close(job.stdoutFd);
            job.stdoutFd = -1;
        }
        else if (revents & (POLLIN | POLLHUP))
            handler.readOutput(job);
        if (job.stdoutFd < 0)
        {
            _cgiPipeOwners.erase(fd);
            queuePollFdRemoval(fd);
        }
    }
    else
    {
        _cgiPipeOwners.erase(owner);
        queuePollFdRemoval(fd);
    }

    handler.reapChild(job);
    if (job.failed || job.outputTooLarge)
    {
        const int stdinFd = job.stdinFd;
        const int stdoutFd = job.stdoutFd;
        handler.abort(job);
        if (stdinFd >= 0)
        {
            _cgiPipeOwners.erase(stdinFd);
            queuePollFdRemoval(stdinFd);
        }
        if (stdoutFd >= 0)
        {
            _cgiPipeOwners.erase(stdoutFd);
            queuePollFdRemoval(stdoutFd);
        }
    }
}

void Server::processCgiTimeouts()
{
    if (_cgiJobs.empty())
        return;
    const std::time_t now = nowMs();
    for (std::map<int, CGIJob>::iterator it = _cgiJobs.begin();
         it != _cgiJobs.end(); ++it)
    {
        CGIJob &job = it->second;
        if (now < job.deadlineMs
            || (job.stdoutFd < 0 && job.childReaped))
            continue;

        job.timedOut = true;
        const int stdinFd = job.stdinFd;
        const int stdoutFd = job.stdoutFd;
        CGIHandler handler;
        handler.abort(job);
        if (stdinFd >= 0)
        {
            _cgiPipeOwners.erase(stdinFd);
            queuePollFdRemoval(stdinFd);
        }
        if (stdoutFd >= 0)
        {
            _cgiPipeOwners.erase(stdoutFd);
            queuePollFdRemoval(stdoutFd);
        }
    }
}

void Server::processCgiJobs()
{
    for (std::map<int, CGIJob>::iterator it = _cgiJobs.begin();
         it != _cgiJobs.end();)
    {
        CGIJob &job = it->second;
        CGIHandler handler;
        handler.reapChild(job);
        if (job.failed || job.outputTooLarge)
        {
            const int stdinFd = job.stdinFd;
            const int stdoutFd = job.stdoutFd;
            handler.abort(job);
            if (stdinFd >= 0)
            {
                _cgiPipeOwners.erase(stdinFd);
                queuePollFdRemoval(stdinFd);
            }
            if (stdoutFd >= 0)
            {
                _cgiPipeOwners.erase(stdoutFd);
                queuePollFdRemoval(stdoutFd);
            }
        }

        if (!handler.isComplete(job))
        {
            ++it;
            continue;
        }

        const int clientFd = it->first;
        ++it;
        Client *client = getClientById(clientFd);
        if (client)
        {
            Response response;
            handler.makeResponse(job, response);
            queueResponse(*client, response);
        }
        cleanupCgiJob(clientFd, false);
    }
}

void Server::queueResponse(Client &client, Response &response)
{
    if (response.statusCode == 413)
        _drainingClients[client.getFd()] = 0;
    client.clearRequestBuffer();
    _requests.erase(client.getFd());
    response.setHeader("Connection", "close");
    std::string serialized_response;
    response.takeMessage(serialized_response);
    client.setResponseBuffer(serialized_response);
    client.setResponseOffset(0);
    client.setResponseReady(true);
}

void Server::handleRead(Client &client)
{
    char read_buffer[65536];
    const ssize_t received_bytes = recv(client.getFd(), read_buffer, sizeof(read_buffer), 0);
    if (received_bytes == 0)
    {
        if (client.getResponseReady())
        {
            disablePollIn(client.getFd());
            return;
        }
        _removeClients.push_back(client.getFd());
        return;
    }
    if (received_bytes < 0)
    {
        _removeClients.push_back(client.getFd());
        return;
    }
    if (client.getResponseReady())
        return;
    if (_drainingClients.count(client.getFd()) != 0 || _cgiJobs.count(client.getFd()))
        return;

    client.appendRequest(read_buffer, received_bytes);

    Request &request = _requests.find(client.getFd())->second;
    Response response;
    bool request_parsed = false;
    bool cgi_started = false;

    try
    {
        std::string &request_buffer = client.getRequestBuffer();
        if (request.headers.empty())
        {
            if (!request.checkHeader(request_buffer))
                return;
            request.HeadersToMap(request_buffer);
            request.readingBody(request_buffer);
            request.RequestLineParsing(request_buffer);
        }

        const ServerConfig &server_config = request.getServerConfig();
        const Locations location = findLocation(server_config, request.path, request.method);
        const size_t max_body_size = location.getBodySize() == 0
            ? server_config.getBodySize() : location.getBodySize();
        if (request.getContentLength() > max_body_size)
        {
            throw 413;
        }

        if (request.getHasContentStatus())
        {
            const bool body_complete = request.checkingBody_framing(request_buffer);
            if (!body_complete)
            {
                return;
            }
        }

        if (request.getTransferEncodingStatus())
        {
            const bool body_complete = request.checkingBody_chuncked(request_buffer, max_body_size);
            if (!body_complete)
            {
                return;
            }
        }

        request.start_parsing(request_buffer);
        request_parsed = true;

        if (request.body.size() > max_body_size)
        {
            throw 413;
        }

        StaticHandler static_handler;
        RedirectHandler redirect_handler;
        CGIHandler cgi_handler;
        UploadHandler upload_handler;
        DeleteHandler delete_handler;
        Handler *selected_handler = &static_handler;

        if (!location.getReturn().empty())
        {
            selected_handler = &redirect_handler;
        }
        else if (!location.getCgiExtension().empty() || !location.getCgiPath().empty())
        {
            selected_handler = &cgi_handler;
        }
        else if (request.method == "POST" && !location.getUploadStore().empty())
        {
            selected_handler = &upload_handler;
        }
        else if (request.method == "DELETE")
        {
            selected_handler = &delete_handler;
        }

        ServerConfig handler_config = server_config;
        handler_config.setBodySize(max_body_size);
        const Handler::e_status handler_status =
            selected_handler->handle(request, response, handler_config, location);

        if (handler_status == Handler::NEED_CGI)
        {
            CGIJob &job = _cgiJobs[client.getFd()];
            cgi_handler.takeJob(job);
            job.serverConfig = server_config;
            job.requestBody.swap(request.body);
            registerCgiJob(client.getFd(), job);
            cgi_started = true;
        }
        else
        {
            const bool handler_finished = handler_status == Handler::DONE;
            const bool response_has_error = response.statusCode >= 400;
            if (!handler_finished && !response_has_error)
            {
                Handler::buildErrorResponse(response, 500, server_config);
            }
        }
    }
    catch (const CGIHandler::ChildFailure &)
    {
        _cgiJobs.clear();
        throw std::runtime_error("CGI child setup or execve failed");
    }
    catch (int status_code)
    {
        Handler::buildErrorResponse(response, status_code, request.getServerConfig());

        if (status_code == 405)
        {
            const Locations location = findLocation(request.getServerConfig(), request.path, request.method);
            const std::vector<std::string> allowed_methods = location.getAllowedMethods();
            std::string allow_header;

            for (size_t i = 0; i < allowed_methods.size(); ++i)
            {
                if (i > 0)
                {
                    allow_header += ", ";
                }
                allow_header += allowed_methods[i];
            }

            response.setHeader("Allow", allow_header);
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "Request error: " << error.what() << std::endl;
        response.clear();

        int status_code = 400;
        if (request_parsed)
        {
            status_code = 500;
        }
        Handler::buildErrorResponse(response, status_code, request.getServerConfig());
    }

    if (cgi_started)
    {
        client.clearRequestBuffer();
        _requests.erase(client.getFd());
        return;
    }
    queueResponse(client, response);
}

void Server::handleWrite(Client &client)
{
    const std::string &res = client.getResponseBuffer();
    size_t offset = client.getResponseOffset();
    ssize_t bytes = send(client.getFd(), res.c_str() + offset, res.length() - offset, MSG_NOSIGNAL);
    if (bytes <= 0)
    {
        client.setResponseReady(false);
        _removeClients.push_back(client.getFd());
        return;
    }
    client.setResponseOffset(offset + bytes);
    if (client.getResponseOffset() == res.size())
    {
        client.setResponseReady(false);
        Server::disablePollOut(client.getFd());
        if (_drainingClients.count(client.getFd()) != 0)
        {

            shutdown(client.getFd(), SHUT_WR);
            _drainingClients[client.getFd()] = std::time(NULL) + 2;
            std::string empty;
            client.setResponseBuffer(empty);
        }
        else
            _removeClients.push_back(client.getFd());
    }
}

void Server::disablePollOut(int fd)
{
    for (size_t i = 0; i < _pollfds.size(); i++)
    {
        if (_pollfds[i].fd == fd)
        {
            _pollfds[i].events &= ~POLLOUT;
            break ;
        }
    }
}
void Server::disablePollIn(int fd)
{
    for (size_t i = 0; i < _pollfds.size(); i++)
    {
        if (_pollfds[i].fd == fd)
        {
            _pollfds[i].events &= ~POLLIN;
            break ;
        }
    }
}

void Server::acceptClient(int fd)
{
    sockaddr_in client_addr;
    socklen_t   client_addr_len = sizeof(client_addr);

    int client_fd = accept(fd, reinterpret_cast<struct sockaddr *>(&client_addr), &client_addr_len);

    if (client_fd == -1)
        throw(std::runtime_error("Error on accept()"));

    if (fcntl(client_fd, F_SETFL, O_NONBLOCK) == -1
        || fcntl(client_fd, F_SETFD, FD_CLOEXEC) == -1)
    {
        close(client_fd);
        throw(std::runtime_error("Error on fcntl()"));
    }
    Listener *listener = NULL;
    for (std::vector<Listener>::iterator it = _listeners.begin(); it != _listeners.end(); ++it)
    {
        if (it->fd == fd)
        {
            listener = &(*it);
            break;
        }
    }
    if (!listener)
        throw std::runtime_error("Listener not found");

    this->_clients.push_back(Client(client_fd, listener));
    _requests.insert(std::make_pair(client_fd, Request(listener->configs)));

    struct pollfd pfd;

    pfd.fd = client_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    this->_pollfds.push_back(pfd);
}

Client* Server::getClientById(int fd)
{
    for (std::vector<Client>::iterator it = _clients.begin(); it != _clients.end(); it++)
    {
        if (it->getFd() == fd)
            return &(*it);
    }
    return (NULL);
}

Listener* Server::FindListener(int port)
{
    for (std::vector<Listener>::iterator it = _listeners.begin(); it != _listeners.end(); ++it)
    {
        if (it->port == port)
            return &(*it);
    }
    return (NULL);
}

void Server::shut_down()
{
    while (!_cgiJobs.empty())
        cleanupCgiJob(_cgiJobs.begin()->first, true);

    for (std::vector<Client>::iterator it = _clients.begin(); it != _clients.end(); ++it)
    {
        if (it->getFd() != -1)
        {
            close (it->getFd());
            it->setFd(-1);
        }
    }
    this->_clients.clear();
    _requests.clear();
    _drainingClients.clear();

    for (std::vector<struct pollfd>::iterator it = _pollfds.begin(); it != _pollfds.end(); ++it)
    {
        if (it->fd != -1)
        {
            close (it->fd);
            it->fd = -1;
        }
    }
    this->_pollfds.clear();
    this->_cgiPipeOwners.clear();
    this->_removePollFds.clear();

    for (std::vector<int>::iterator it = _server_fds.begin(); it != _server_fds.end(); ++it)
    {
        if (*it != -1)
        {
            close(*it);
            *it = -1;
        }
    }
    this->_server_fds.clear();
}
