#include "DeleteHandler.hpp"
#include <cstdio>
#include <cstring>
#include <dirent.h>

static int hexValue(char c)
{
    if (c >= '0' && c <= '9')
        return (c - '0');
    if (c >= 'a' && c <= 'f')
        return (c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return (c - 'A' + 10);
    return (-1);
}

static bool decodeQueryFilename(const std::string &query, std::string &filename)
{
    const std::string prefix = "filename=";
    if (query.compare(0, prefix.size(), prefix) != 0
        || query.find('&') != std::string::npos)
        return (false);

    const std::string encoded = query.substr(prefix.size());
    filename.clear();
    for (size_t i = 0; i < encoded.size(); ++i)
    {
        unsigned char c = static_cast<unsigned char>(encoded[i]);
        if (c == '+')
            c = ' ';
        else if (c == '%')
        {
            if (i + 2 >= encoded.size())
                return (false);
            const int high = hexValue(encoded[i + 1]);
            const int low = hexValue(encoded[i + 2]);
            if (high < 0 || low < 0)
                return (false);
            c = static_cast<unsigned char>((high << 4) | low);
            i += 2;
        }

        if (c == 0 || c < 32 || c == 127 || c == '/' || c == '\\')
            return (false);
        filename += static_cast<char>(c);
    }
    return (!filename.empty() && filename != "." && filename != "..");
}

static bool directoryIsEmpty(const std::string &path)
{
    DIR *dir = opendir(path.c_str());
    if (dir == NULL)
        return (false);
    bool empty = true;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL)
    {
        const std::string name(entry->d_name);
        if (name != "." && name != "..")
        {
            empty = false;
            break;
        }
    }
    closedir(dir);
    return (empty);
}

DeleteHandler::DeleteHandler() {}

DeleteHandler::~DeleteHandler() {}

Handler::e_status DeleteHandler::handle(const Request &req, Response &res,
                                        const ServerConfig &srv,
                                        const Locations &loc)
{
    const std::vector<std::string> &methods = loc.getAllowedMethods();
    bool policyAllows = false;
    for (size_t i = 0; i < methods.size(); ++i)
    {
        if (methods[i] == "DELETE")
        {
            policyAllows = true;
            break;
        }
    }
    if (!policyAllows)
    {
        if (methods.empty())
        {
            buildError(res, 405);
            res.setHeader("Allow", "DELETE");
        }
        else
            return (notAllowed(res, loc));
        return (DONE);
    }
    if (req.method != "DELETE")
    {
        return (notAllowed(res, loc));
    }

    const std::string &root = loc.getRoot().empty() ? srv.getRoot()
                                                    : loc.getRoot();
    std::string filePath;
    if (!req.query.empty())
    {
        std::string locationPath = loc.getPath();
        while (locationPath.size() > 1
               && locationPath[locationPath.size() - 1] == '/')
            locationPath.erase(locationPath.size() - 1);
        std::string requestPath = req.path;
        while (requestPath.size() > 1
               && requestPath[requestPath.size() - 1] == '/')
            requestPath.erase(requestPath.size() - 1);

        std::string filename;
        if (requestPath != locationPath
            || !decodeQueryFilename(req.query, filename))
        {
            buildError(res, 400);
            return (DONE);
        }

        std::string directoryPath;
        if (!resolvePath(root, locationPath, directoryPath)
            || !resolvePath(directoryPath, "/" + filename, filePath))
        {
            buildError(res, 403);
            return (DONE);
        }
        if (!isFile(filePath))
        {
            buildError(res, 404);
            return (DONE);
        }
        if (!removeFile(filePath))
        {
            buildError(res, 500);
            return (DONE);
        }
        res.clear();
        res.setStatus(204, "No Content");
        return (DONE);
    }

    if (!resolvePath(root, req.path, filePath))
    {
        buildError(res, 403);
        return (DONE);
    }

    if (isFile(filePath))
    {
        if (!removeFile(filePath))
        {
            buildError(res, 500);
            return (DONE);
        }
        res.clear();
        res.setStatus(204, "No Content");
        return (DONE);
    }
    if (isDirectory(filePath))
    {
        if (!directoryIsEmpty(filePath))
        {
            buildError(res, 409);
            return (DONE);
        }
        if (!removeDirectory(filePath))
        {
            buildError(res, 500);
            return (DONE);
        }
        res.clear();
        res.setStatus(204, "No Content");
        return (DONE);
    }

    buildError(res, 404);
    return (DONE);
}

bool DeleteHandler::removeFile(const std::string &path) const
{
    return (std::remove(path.c_str()) == 0);
}

bool DeleteHandler::removeDirectory(const std::string &path) const
{
    return (rmdir(path.c_str()) == 0);
}
