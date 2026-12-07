#pragma once

#include "Request.hpp"

class HandlerSelector
{
public:
    // The request must outlive this object.
    HandlerSelector(const Request &request);

    const Request       &getRequest() const;
    const ServerConfig  &getServerConfig() const;
    const Locations     &getLocation() const;

private:
    const Request &_request;
    const ServerConfig &_server_config;
    Locations _location;
};
