#include "Handler.hpp"
#include <sys/stat.h>
#include <fstream>
#include <sstream>

static bool resolvePathHelper(const std::string &root, const std::string &requestPath, std::string &outPath)
{
    if (requestPath.find('\0') != std::string::npos)
        return false;

    std::string base = root;
    while (base.size() > 1 && base[base.size() - 1] == '/')
        base.erase(base.size() - 1);
    if (base == "/")
        base.clear();

    std::vector<std::string> segments;
    size_t i = 0;
    while (i < requestPath.size())
    {
        while (i < requestPath.size() && requestPath[i] == '/')
            ++i;
        size_t start = i;
        while (i < requestPath.size() && requestPath[i] != '/')
            ++i;
        if (i == start)
            continue;
        std::string segment = requestPath.substr(start, i - start);
        if (segment == ".")
            continue;
        if (segment == "..")
        {
            if (segments.empty())
                return false;
            segments.pop_back();
            continue;
        }
        segments.push_back(segment);
    }

    outPath = base;
    for (size_t s = 0; s < segments.size(); ++s)
        outPath += "/" + segments[s];
    if (outPath.empty())
        outPath = "/";
    return true;
}

static bool isFileHelper(const std::string &path)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return false;
    return S_ISREG(st.st_mode) != 0;
}

static bool readFileHelper(const std::string &path, std::string &content)
{
    std::ifstream file(path.c_str(), std::ios::in | std::ios::binary);
    if (!file.is_open())
        return false;
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (file.bad())
        return false;
    content = buffer.str();
    return true;
}

static std::string errorPageRoot(const ServerConfig &srv)
{
    std::string root = srv.getRoot();
    if (!root.empty())
        return root;

    const std::vector<Locations> locations = srv.getLocations();
    for (size_t i = 0; i < locations.size(); ++i)
    {
        if (locations[i].getPath() == "/")
            return locations[i].getRoot();
    }
    return "";
}

Handler::Handler() {}

Handler::~Handler() {}

void Handler::buildErrorResponse(Response &res, int statusCode, const ServerConfig &srv)
{
    res.clear();

    const std::map<int, std::string> errorPages = srv.getErrorPages();
    std::map<int, std::string>::const_iterator it = errorPages.find(statusCode);
    if (it != errorPages.end())
    {
        const std::string root = errorPageRoot(srv);
        std::string pagePath;
        std::string content;
        if (!root.empty() && resolvePathHelper(root, it->second, pagePath) && isFileHelper(pagePath) && readFileHelper(pagePath, content))
        {
            res.setError(statusCode, content);
            return;
        }
    }
    res.setError(statusCode);
}

void Handler::buildError(Response &res, int statusCode, const ServerConfig &srv) const
{
    buildErrorResponse(res, statusCode, srv);
}

bool Handler::resolvePath(const std::string &root, const std::string &requestPath, std::string &outPath) const
{
    return resolvePathHelper(root, requestPath, outPath);
}

bool Handler::isMethodAllowed(const Request &req, const Locations &loc) const
{
    const std::vector<std::string> &methods = loc.getAllowedMethods();

    if (methods.empty())
        return true;

    for (size_t i = 0; i < methods.size(); ++i)
    {
        if (methods[i] == req.method)
            return true;
    }
    return false;
}

Handler::e_status Handler::notAllowed(Response &res, const Locations &loc, const ServerConfig &srv) const
{
    const std::vector<std::string> &methods = loc.getAllowedMethods();
    std::string allow;
    for (size_t i = 0; i < methods.size(); ++i)
    {
        if (i > 0)
            allow += ", ";
        allow += methods[i];
    }
    buildError(res, 405, srv);
    if (!allow.empty())
        res.setHeader("Allow", allow);
    return (DONE);
}

bool Handler::isFile(const std::string &path) const
{
    return isFileHelper(path);
}

bool Handler::isDirectory(const std::string &path) const
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return false;
    return S_ISDIR(st.st_mode) != 0;
}
