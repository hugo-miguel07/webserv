#pragma once
#include "Handler.hpp"

class DeleteHandler : public Handler
{
public:
    DeleteHandler();
    ~DeleteHandler();

    e_status handle(const Request &req, Response &res, const ServerConfig &srv, const Locations &loc);
    bool removeDirectory(const std::string &path) const;
    bool removeFile(const std::string &path) const;
};
