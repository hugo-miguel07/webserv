#include "Server.hpp"
#include "HandlerSelector.hpp"
#include "Response.hpp"
#include "Client.hpp"
#include "Request.hpp"
#include <cerrno>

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

void Server::enablePollOut()
{
    for (size_t i = 0; i < _pollfds.size(); i++)
    {
        if (isServerFd(_pollfds[i].fd))
            continue;
        Client *client = getClientById(_pollfds[i].fd);
        if (client && client->getResponseReady())
            _pollfds[i].events = POLLOUT;
        else
            _pollfds[i].events = POLLIN;
    }
}

void Server::run()
{
    while (g_running)
    {
        Server::enablePollOut();
        int ret = poll(_pollfds.data(), _pollfds.size(), -1);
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
            if (_pollfds[i].revents & POLLIN)
            {  
                if (isServerFd(_pollfds[i].fd))
                    Server::acceptClient(_pollfds[i].fd);
                else
                {
                    Client *client = getClientById(_pollfds[i].fd);
                    if (client)
                        Server::handleRead(*client);
                }
            }
            if (_pollfds[i].revents & POLLOUT)
            {
                Client *client = getClientById(_pollfds[i].fd);
                if (client)
                    Server::handleWrite(*client);
            }
        }
        Server::removeClients();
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
                close(it->getFd());
                _requests.erase(it->getFd());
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

void Server::handleRead(Client &client)
{
    if (client.getResponseReady())
        return;
    Request &request = _requests.find(client.getFd())->second;
    char read_buffer[65536];
    const size_t read_size = request.limitReadSize(client.getRequestBuffer().size(), sizeof(read_buffer));
    const ssize_t received_bytes = recv(client.getFd(), read_buffer, read_size, 0);
    if (received_bytes <= 0)
    {
        _removeClients.push_back(client.getFd());
        return;
    }

    client.appendRequest(read_buffer, received_bytes);

    Response response;
    bool request_parsed = false;

    try
    {
        request_parsed = request.start_parsing(client.getRequestBuffer());
        if (!request_parsed)
            return;
        const size_t max_body_size = request.getServerConfig().getMaxBodySize(request.path, request.method);
        if (request.getAnnouncedBodySize() > max_body_size)
        {
            throw 413;
        }

        response.setError(501);
    }
    catch (int status_code)
    {
        response.clear();
        response.setError(status_code);

        if (status_code == 405)
        {
            const HandlerSelector handler(request);
            const std::vector<std::string> allowed_methods = handler.getLocation().getAllowedMethods();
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
        response.setError(status_code);
    }

    client.clearRequestBuffer();
    // The HandlerSelector in the 405 branch has gone out of scope.
    _requests.erase(client.getFd());
    response.setHeader("Connection", "close");
    std::string serialized_response = response.toString();
    client.setResponseBuffer(serialized_response);
    client.setResponseOffset(0);
    client.setResponseReady(true);
}

void Server::handleWrite(Client &client)
{
    const std::string &res = client.getResponseBuffer();
    size_t offset = client.getResponseOffset();
    ssize_t bytes = send(client.getFd(), res.c_str() + offset, res.length() - offset, MSG_NOSIGNAL);
    if (bytes <= 0)
    {
        if (bytes < 0)
            return;
        client.setResponseReady(false);
        _removeClients.push_back(client.getFd());
        return;
    }
    client.setResponseOffset(offset + bytes);
    if (client.getResponseOffset() == res.size())
    {
        client.setResponseReady(false);
        Server::disablePollOut(client.getFd());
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

void Server::acceptClient(int fd)
{
    sockaddr_in client_addr;
    socklen_t   client_addr_len = sizeof(client_addr);

    int client_fd = accept(fd, reinterpret_cast<struct sockaddr *>(&client_addr), &client_addr_len);

    if (client_fd == -1)
        throw(std::runtime_error("Error on accept()"));

    if (fcntl(client_fd, F_SETFL, O_NONBLOCK) == -1)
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
    
    for (std::vector<struct pollfd>::iterator it = _pollfds.begin(); it != _pollfds.end(); ++it)
    {
        if (it->fd != -1)
        {
            close (it->fd);
            it->fd = -1;
        }
    }
    this->_pollfds.clear();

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
