#include "Server.hpp"
#include "Client.hpp"
#include "Request.hpp"
#include "Response.hpp"
#include "Handler.hpp"
#include "StaticHandler.hpp"
#include "UploadHandler.hpp"
#include "DeleteHandler.hpp"
#include "DirectoryListingHandler.hpp"
#include "RedirectHandler.hpp"
#include "CGIHandler.hpp"
#include <cstdio>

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
        int reuse = 1;
        if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR,
                       &reuse, sizeof(reuse)) == -1)
        {
            close(server_fd);
            throw(std::runtime_error("Error on setsockopt()"));
        }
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
            perror("bind");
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
            _pollfds[i].events |= POLLOUT;
        else
            _pollfds[i].events &= ~POLLOUT;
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
                _clients.erase(it);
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
    char    buffer[4096];
    Request req(client);
    bool    header_status;
    bool    request_ready = false;

    ssize_t bytes = recv(client.getFd(), buffer, sizeof(buffer), 0);
    if (bytes > 0)
    {
        client.appendRequest(buffer, bytes);
        /*==============================Request complete & RequestParser======================*/
        try
        {
        header_status = req.checkHeader(client.getRequestBuffer());

        if (req.getHasContentStatus() && req.getTransferEncodingStatus())
            throw std::runtime_error("Invalid request format");
    
        if (header_status && req.getHasContentStatus())
        {
            req.readingBody(client.getRequestBuffer());

            if (req.checkingBody_framing(client.getRequestBuffer()))
            {
                std::cout << "Framing complete" << std::endl;
                req.start_parsing(client.getRequestBuffer());
                request_ready = true;
            }
            else
                std::cout << "Framing not complete" << std::endl;
        }
        else if (header_status && req.getTransferEncodingStatus())
        {
            req.readingBody(client.getRequestBuffer());

            if (req.checkingBody_chuncked(client.getRequestBuffer()))
            {
                std::cout << "Chuncked complete" << std::endl;
                req.start_parsing(client.getRequestBuffer());
                request_ready = true;
            }
            else
                std::cout << "Chuncked not complete" << std::endl;
        }
        else if (!header_status)
            std::cout << "header not complete" << std::endl;
        else
        {
            std::cout << "Request (no body) complete" << std::endl;
            req.start_parsing(client.getRequestBuffer());
            request_ready = true;
        }
        }
        catch (const std::exception &e)
        {
            /* Malformed request: answer 400 instead of killing the server */
            std::cout << "Bad request: " << e.what() << std::endl;
            Response bad;
            bad.setError(400);
            std::string badStr = bad.toString();
            client.appendResponse(badStr.c_str(), badStr.size());
            client.setResponseReady(true);
            header_status = false;
        }
        /*==============================================================================*/
        if (request_ready)
        {
            client.setConfig(req.getConfig());

            /* Select the appropriate handler based on the request method and location */
            std::string method = req.method;
            std::string path = req.path;

            /* Get the server's locations */
            const std::vector<Locations> &locations = req.getConfig().getLocations();

            /* Find the best matching location */
            size_t selected = 0;
            size_t selectedLength = 0;
            bool found = false;

            for (size_t i = 0; i < locations.size(); ++i)
            {
                std::string locationPath = locations[i].getPath();
                bool prefix = path.find(locationPath) == 0;
                bool boundary = locationPath == "/"
                    || path.size() == locationPath.size()
                    || (path.size() > locationPath.size()
                        && path[locationPath.size()] == '/');

                if (prefix && boundary && locationPath.size() > selectedLength)
                {
                    selected = i;
                    selectedLength = locationPath.size();
                    found = true;
                }
            }

            /* Create the appropriate handler and generate response */
            Response response;
            Handler::e_status status = Handler::ERROR;

            if (found)
            {
                const Locations &loc = locations[selected];
                std::vector<std::string> allowedMethods = loc.getAllowedMethods();

                /* Check if method is allowed for this location */
                bool methodAllowed = false;
                for (size_t j = 0; j < allowedMethods.size(); ++j)
                {
                    if (method == allowedMethods[j])
                    {
                        methodAllowed = true;
                        break;
                    }
                }

                const std::string cgiExt = loc.getCgiExtension();
                bool isCgi = !cgiExt.empty() && path.size() >= cgiExt.size()
                    && path.compare(path.size() - cgiExt.size(), cgiExt.size(), cgiExt) == 0;

                if (!loc.getReturn().empty())
                {
                    /* Redirect configured for this location (return directive) */
                    RedirectHandler redirectHandler;
                    status = redirectHandler.handle(req, response, req.getConfig(), loc);
                }
                else if (!methodAllowed)
                {
                    /* Method not allowed - StaticHandler builds the 405 */
                    StaticHandler staticHandler;
                    status = staticHandler.handle(req, response, req.getConfig(), loc);
                }
                else if (isCgi)
                {
                    /* Script with configured cgi_extension - use CGIHandler */
                    CGIHandler cgiHandler;
                    status = cgiHandler.handle(req, response, req.getConfig(), loc);
                }
                else if (method == "GET" || method == "HEAD")
                {
                    /* GET/HEAD - use StaticHandler */
                    StaticHandler staticHandler;
                    status = staticHandler.handle(req, response, req.getConfig(), loc);
                }
                else if (method == "POST")
                {
                    /* POST - check for upload or static file */
                    UploadHandler uploadHandler;
                    status = uploadHandler.handle(req, response, req.getConfig(), loc);
                }
                else if (method == "DELETE")
                {
                    /* DELETE - use DeleteHandler */
                    DeleteHandler deleteHandler;
                    status = deleteHandler.handle(req, response, req.getConfig(), loc);
                }
                else
                {
                    /* Default - StaticHandler will handle 405 */
                    StaticHandler staticHandler;
                    status = staticHandler.handle(req, response, req.getConfig(), loc);
                }

                /* Convert handler response to client response buffer */
                if (status == Handler::DONE)
                {
                    std::string resStr = response.toString();
                    client.appendResponse(resStr.c_str(), resStr.size());
                    client.setResponseReady(true);
                }
            }
            else
            {
                /* No matching location - use default root */
                StaticHandler staticHandler;
                status = staticHandler.handle(req, response, req.getConfig(), Locations());

                /* Convert handler response to client response buffer */
                if (status == Handler::DONE)
                {
                    std::string resStr = response.toString();
                    client.appendResponse(resStr.c_str(), resStr.size());
                    client.setResponseReady(true);
                }
            }
        }
        if (request_ready)
        {
            client.clearRequestBuffer();
            client.setResponseOffset(0);
        }
        std::cout << "recv complete" << std::endl;
    }
    else if (bytes == 0)
        _removeClients.push_back(client.getFd());
    else
        std::cout << "Error at request reading\n";
}

void Server::handleWrite(Client &client)
{
    const std::string &res = client.getResponseBuffer();
    size_t offset = client.getResponseOffset();
    ssize_t bytes = send(client.getFd(), res.c_str() + offset, res.length() - offset, 0);
    if (bytes == -1)
        throw(std::runtime_error("Error on send()"));
    client.setResponseOffset(offset + bytes);
    if (client.getResponseOffset() == res.size())
    {
        Server::disablePollOut(client.getFd());
        client.clearResponseBuffer();
        client.setResponseOffset(0);
        client.setResponseReady(false);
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

    struct pollfd pfd;

    pfd.fd = client_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    this->_pollfds.push_back(pfd);
    std::cout << "clients: " << _clients.size() << std::endl;
    std::cout << "poll: " << _pollfds.size() << std::endl;

    std::cout << "Client created!" << std::endl;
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
