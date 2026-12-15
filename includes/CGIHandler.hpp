#pragma once
#include "CGIJob.hpp"
#include "Handler.hpp"

class CGIHandler : public Handler
{
public:
    CGIHandler();
    ~CGIHandler();

    e_status handle(const Request &req, Response &res,
                    const ServerConfig &srv, const Locations &loc);
    void    takeJob(CGIJob &job);
    bool    writeInput(CGIJob &job);
    bool    readOutput(CGIJob &job);
    void    reapChild(CGIJob &job);
    bool    isComplete(const CGIJob &job) const;
    void    makeResponse(const CGIJob &job, Response &res);
    void    abort(CGIJob &job);
    static std::time_t nowMs();

private:
    bool    isScript(const std::string &filePath,
                     const std::vector<std::string> &cgiExtensions) const;

    char    **buildEnv(const std::string &interpreter,
                       const std::string &scriptPath,
                       const Request &req, const std::string &scriptName);

    void    freeEnv(char **env) const;

    bool    launch(const std::string &scriptPath,
                   const std::string &interpreter, const Request &req,
                   const std::string &scriptName, CGIJob &job);

    std::vector<std::string>    _envStore;
    CGIJob                      _pendingJob;
};
