#pragma once
#include "Handler.hpp"

class DeleteHandler : public Handler
{
public:
    DeleteHandler();
    ~DeleteHandler();

    e_status handle(const Request &req, Response &res,
                    const ServerConfig &srv, const Locations &loc);
};
