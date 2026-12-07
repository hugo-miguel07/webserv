#include "HandlerSelector.hpp"

HandlerSelector::HandlerSelector(const Request &request)
    : _request(request),
      _server_config(_request.getServerConfig()),
      _location(_server_config.findLocation(_request.path, _request.method))
{
}

const Request &HandlerSelector::getRequest() const
{
    return _request;
}

const ServerConfig &HandlerSelector::getServerConfig() const
{
    return _server_config;
}

const Locations &HandlerSelector::getLocation() const
{
    return _location;
}
