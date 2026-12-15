#include "utils.hpp"
#include "CGIHandler.hpp"
#include <fstream>
#include <sstream>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/stat.h>


static const int    CGI_TIMEOUT_MS = 5000;
static const int    CGI_MAX_RUNTIME_MS = 120000;
static const size_t CGI_MAX_OUTPUT = 128u * 1024u * 1024u;

static void closeEnd(int &fd)
{
    if (fd >= 0)
    {
        close(fd);
        fd = -1;
    }
}

static std::string toLowerCopy(const std::string &s)
{
    std::string out(s);
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(out[i])));
    return (out);
}

static std::string trimCopy(const std::string &s)
{
    size_t b = s.find_first_not_of(" \t");
    if (b == std::string::npos)
        return ("");
    size_t e = s.find_last_not_of(" \t");
    return (s.substr(b, e - b + 1));
}

static bool parseCgiOutput(std::string &raw, Response &res)
{
    size_t headEnd = raw.find("\r\n\r\n");
    size_t sepLen = 4;
    if (headEnd == std::string::npos)
    {
        headEnd = raw.find("\n\n");
        sepLen = 2;
    }
    if (headEnd == std::string::npos)
        return (false);

    std::string head = raw.substr(0, headEnd);


    bool hasContentType = false;
    size_t pos = 0;
    while (pos < head.size())
    {
        size_t eol = head.find('\n', pos);
        std::string line = (eol == std::string::npos)
                               ? head.substr(pos)
                               : head.substr(pos, eol - pos);
        pos = (eol == std::string::npos) ? head.size() : eol + 1;
        if (!line.empty() && line[line.size() - 1] == '\r')
            line.erase(line.size() - 1);
        if (line.empty())
            continue;

        size_t colon = line.find(':');
        if (colon == std::string::npos)
            return (false);
        std::string name = trimCopy(line.substr(0, colon));
        std::string value = trimCopy(line.substr(colon + 1));
        std::string lowerName = toLowerCopy(name);

        if (lowerName == "status")
        {
            unsigned int code;
            if (!parseDecimal(value.substr(0, value.find_first_not_of("0123456789")), 599, code)
                || code < 100)
                return (false);
            size_t d = value.find_first_not_of("0123456789");
            std::string reason = (d == std::string::npos)
                                     ? std::string("")
                                     : trimCopy(value.substr(d));
            res.setStatus(code, reason);
        }
        else if (lowerName == "content-type")
        {
            res.setHeader("Content-Type", value);
            hasContentType = true;
        }
        else if (lowerName == "location")
        {
            res.setHeader("Location", value);
        }
        else if (lowerName == "content-length"
                 || lowerName == "transfer-encoding")
        {
            continue;
        }
        else
        {
            res.setHeader(name, value);
        }
    }

    if (!hasContentType)
        return (false);
    raw.erase(0, headEnd + sepLen);
    res.body.swap(raw);
    return (true);
}


CGIHandler::CGIHandler()
    : _envStore(),
      _pendingJob()
{
}

CGIHandler::~CGIHandler()
{
    abort(_pendingJob);
}


Handler::e_status CGIHandler::handle(const Request &req, Response &res,
                                     const ServerConfig &srv,
                                     const Locations &loc)
{
    static bool sigpipeIgnored = false;
    if (!sigpipeIgnored)
    {
        signal(SIGPIPE, SIG_IGN);
        sigpipeIgnored = true;
    }
    if (_pendingJob.pid > 0 || _pendingJob.stdinFd >= 0
        || _pendingJob.stdoutFd >= 0)
        abort(_pendingJob);

    if (req.method != "GET" && req.method != "POST")
    {
        buildError(res, 405);
        res.setHeader("Allow", "GET, POST");
        return (DONE);
    }

    const std::string &root = loc.getRoot().empty() ? srv.getRoot()
                                                    : loc.getRoot();
    std::string scriptPath;
    if (!resolvePath(root, req.path, scriptPath))
    {
        buildError(res, 403);
        return (DONE);
    }

    std::vector<std::string> cgiExts;
    if (!loc.getCgiExtension().empty())
    {
        cgiExts.push_back(loc.getCgiExtension());
    }
    if (!isScript(scriptPath, cgiExts))
    {
        buildError(res, 400);
        return (DONE);
    }

    const bool extensionRoute = !loc.getPath().empty() && loc.getPath()[0] == '.';
    if (!extensionRoute && !isFile(scriptPath))
    {
        buildError(res, 404);
        return (DONE);
    }

    const std::string interpreter = loc.getCgiPath();
    if (interpreter.empty())
    {
        buildError(res, 500);
        return (DONE);
    }

    const std::string scriptName = extensionRoute ? "" : req.path;
    if (!launch(scriptPath, interpreter, req, scriptName, _pendingJob))
    {
        buildError(res, 500);
        return (ERROR);
    }

    return (NEED_CGI);
}

void CGIHandler::takeJob(CGIJob &job)
{
    job = _pendingJob;
    _pendingJob = CGIJob();
}

bool CGIHandler::writeInput(CGIJob &job)
{
    if (job.stdinFd < 0)
        return (true);
    if (job.bytesSent >= job.requestBody.size())
    {
        closeEnd(job.stdinFd);
        return (true);
    }

    const size_t remaining = job.requestBody.size() - job.bytesSent;
    const size_t count = remaining < 65536 ? remaining : 65536;
    const ssize_t written = write(job.stdinFd,
                                  job.requestBody.data() + job.bytesSent,
                                  count);
    if (written < 0)
        return (true);
    if (written == 0)
    {
        job.failed = true;
        closeEnd(job.stdinFd);
        return (false);
    }

    job.bytesSent += static_cast<size_t>(written);
    job.progress(nowMs());
    if (job.bytesSent == job.requestBody.size())
    {
        closeEnd(job.stdinFd);
        std::string().swap(job.requestBody);
    }
    return (true);
}

bool CGIHandler::readOutput(CGIJob &job)
{
    if (job.stdoutFd < 0)
        return (true);

    char buffer[65536];
    const ssize_t received = read(job.stdoutFd, buffer, sizeof(buffer));
    if (received == 0)
    {
        closeEnd(job.stdoutFd);
        return (true);
    }
    if (received < 0)
        return (true);
    if (static_cast<size_t>(received) > CGI_MAX_OUTPUT - job.output.size())
    {
        job.outputTooLarge = true;
        closeEnd(job.stdoutFd);
        return (false);
    }

    job.output.append(buffer, static_cast<size_t>(received));
    job.progress(nowMs());
    return (true);
}

void CGIHandler::reapChild(CGIJob &job)
{
    if (job.pid <= 0 || job.childReaped)
        return;

    const pid_t result = waitpid(job.pid, &job.waitStatus, WNOHANG);
    if (result == job.pid)
    {
        job.childReaped = true;
        job.pid = -1;
    }
    else if (result < 0)
    {
        job.failed = true;
        job.childReaped = true;
        job.pid = -1;
    }
}

bool CGIHandler::isComplete(const CGIJob &job) const
{
    return (job.stdoutFd < 0 && job.childReaped);
}

void CGIHandler::makeResponse(CGIJob &job, Response &res)
{
    if (job.timedOut)
    {
        buildError(res, 504);
        return;
    }
    if (job.failed || job.outputTooLarge || !job.childReaped
        || !WIFEXITED(job.waitStatus) || WEXITSTATUS(job.waitStatus) != 0
        || job.output.empty())
    {
        buildError(res, 502);
        return;
    }

    res.clear();
    if (!parseCgiOutput(job.output, res))
        buildError(res, 502);
}

void CGIHandler::abort(CGIJob &job)
{
    if (job.pid > 0 && !job.childReaped)
    {
        kill(job.pid, SIGKILL);
        if (waitpid(job.pid, &job.waitStatus, 0) != job.pid)
            job.failed = true;
        job.childReaped = true;
        job.pid = -1;
    }
    closeEnd(job.stdinFd);
    closeEnd(job.stdoutFd);
}

bool CGIHandler::isScript(const std::string &filePath,
                          const std::vector<std::string> &cgiExtensions) const
{
    if (cgiExtensions.empty())
        return (true);

    size_t dot = filePath.rfind('.');
    if (dot == std::string::npos)
        return (false);
    std::string ext = toLowerCopy(filePath.substr(dot));

    for (size_t i = 0; i < cgiExtensions.size(); ++i)
    {
        std::string want = cgiExtensions[i];
        if (want.empty())
            continue;
        if (want[0] != '.')
            want = "." + want;
        if (ext == toLowerCopy(want))
            return (true);
    }
    return (false);
}


char **CGIHandler::buildEnv(const std::string &interpreter,
                            const std::string &scriptPath,
                            const Request &req, const std::string &scriptName)
{
    (void)interpreter;

    _envStore.clear();
    _envStore.push_back("GATEWAY_INTERFACE=CGI/1.1");
    _envStore.push_back("SERVER_SOFTWARE=webserv/1.0");
    _envStore.push_back("SERVER_PROTOCOL=" + req.version);
    std::ostringstream port;
    port << req.getServerConfig().getPort();
    _envStore.push_back("SERVER_PORT=" + port.str());
    _envStore.push_back("REQUEST_METHOD=" + req.method);
    _envStore.push_back("QUERY_STRING=" + req.query);
    _envStore.push_back("REQUEST_URI=" + req.path
                        + (req.query.empty() ? "" : "?" + req.query));
    _envStore.push_back("PATH_INFO=" + req.path);
    _envStore.push_back("SCRIPT_NAME=" + scriptName);
    _envStore.push_back("SCRIPT_FILENAME=" + scriptPath);

    std::ostringstream len;
    len << req.body.size();
    _envStore.push_back("CONTENT_LENGTH=" + len.str());
    std::string ctype = req.getHeader("content-type");
    if (!ctype.empty())
        _envStore.push_back("CONTENT_TYPE=" + ctype);

    for (std::map<std::string, std::string>::const_iterator it = req.headers.begin();
         it != req.headers.end(); ++it)
    {
        const std::string name = toLowerCopy(it->first);
        if (name == "content-length" || name == "content-type"
            || name == "transfer-encoding")
            continue;
        std::string environmentName = "HTTP_";
        for (size_t i = 0; i < name.size(); ++i)
        {
            const unsigned char character = static_cast<unsigned char>(name[i]);
            environmentName += character == '-' ? '_'
                : static_cast<char>(std::toupper(character));
        }
        _envStore.push_back(environmentName + "=" + it->second);
    }

    char **env = new char *[_envStore.size() + 1];
    for (size_t i = 0; i < _envStore.size(); ++i)
        env[i] = const_cast<char *>(_envStore[i].c_str());
    env[_envStore.size()] = NULL;
    return (env);
}

void CGIHandler::freeEnv(char **env) const
{
    if (env != NULL)
        delete[] env;
}

static bool absolutePath(const std::string &path, std::string &resolvedPath)
{
    if (path.empty() || access(path.c_str(), F_OK) != 0)
        return false;
    if (path[0] == '/')
        resolvedPath = path;
    else
    {
        const char *pwd = std::getenv("PWD");
        std::string base = pwd ? pwd : "";
        struct stat here;
        struct stat dir;
        if (base.empty() || base[0] != '/' || stat(".", &here) != 0
            || stat(base.c_str(), &dir) != 0 || here.st_dev != dir.st_dev
            || here.st_ino != dir.st_ino)
        {
            std::ifstream info("/proc/self/stat");
            int pid;
            if (!(info >> pid) || pid <= 0)
                return false;
            base = "/proc/" + to_string(pid) + "/cwd";
        }
        resolvedPath = base + "/" + path;
    }
    return true;
}

static std::string directoryName(const std::string &path)
{
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos)
        return (".");
    if (slash == 0)
        return ("/");
    return (path.substr(0, slash));
}

static bool setNonBlocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    return (flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0
            && fcntl(fd, F_SETFD, FD_CLOEXEC) >= 0);
}

bool CGIHandler::launch(const std::string &scriptPath,
                        const std::string &interpreter, const Request &req,
                        const std::string &scriptName, CGIJob &job)
{
    std::string absoluteScript;
    std::string absoluteInterpreter;
    if (!absolutePath(interpreter, absoluteInterpreter))
        return (false);
    if (scriptName.empty())
    {
        const std::string parent = directoryName(scriptPath);
        if (!isDirectory(parent) || !absolutePath(parent, absoluteScript))
            return (false);
        absoluteScript += "/" + scriptPath.substr(scriptPath.rfind('/') + 1);
    }
    else if (!absolutePath(scriptPath, absoluteScript))
        return (false);

    int inputPipe[2] = {-1, -1};
    int outputPipe[2] = {-1, -1};
    if (pipe(inputPipe) != 0)
        return (false);
    if (pipe(outputPipe) != 0)
    {
        closeEnd(inputPipe[0]);
        closeEnd(inputPipe[1]);
        return (false);
    }

    char **envp = buildEnv(absoluteInterpreter, absoluteScript, req, scriptName);

    pid_t pid = fork();
    if (pid < 0)
    {
        freeEnv(envp);
        closeEnd(inputPipe[0]);
        closeEnd(inputPipe[1]);
        closeEnd(outputPipe[0]);
        closeEnd(outputPipe[1]);
        return (false);
    }

    if (pid == 0)
    {
        if (dup2(inputPipe[0], STDIN_FILENO) == -1
            || dup2(outputPipe[1], STDOUT_FILENO) == -1)
        {
            freeEnv(envp);
            throw ChildFailure();
        }

        close(inputPipe[0]);
        close(inputPipe[1]);
        close(outputPipe[0]);
        close(outputPipe[1]);

        char *argv[3];
        argv[0] = const_cast<char *>(absoluteInterpreter.c_str());
        argv[1] = const_cast<char *>(absoluteScript.c_str());
        argv[2] = NULL;

        if (chdir(directoryName(absoluteScript).c_str()) == -1)
        {
            freeEnv(envp);
            throw ChildFailure();
        }
        execve(absoluteInterpreter.c_str(), argv, envp);
        freeEnv(envp);
        throw ChildFailure();
    }

    freeEnv(envp);
    closeEnd(inputPipe[0]);
    closeEnd(outputPipe[1]);

    if (!setNonBlocking(inputPipe[1]) || !setNonBlocking(outputPipe[0]))
    {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        closeEnd(inputPipe[1]);
        closeEnd(outputPipe[0]);
        return (false);
    }

    job.pid = pid;
    job.stdinFd = inputPipe[1];
    job.stdoutFd = outputPipe[0];

    job.idleMs = CGI_TIMEOUT_MS;
    int totalMs = CGI_MAX_RUNTIME_MS;
    const char *timeoutValue = std::getenv("WEBSERV_CGI_TIMEOUT_MS");
    if (timeoutValue && *timeoutValue)
    {
        std::istringstream input(timeoutValue);
        int configured;
        if ((input >> configured) && input.eof() && configured > 0)
            job.idleMs = totalMs = configured;
    }
    const std::time_t start = nowMs();
    job.hardDeadlineMs = start + totalMs;
    job.progress(start);

    if (req.body.empty())
        closeEnd(job.stdinFd);
    return (true);
}
