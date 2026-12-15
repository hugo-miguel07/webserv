#include "DeleteHandler.hpp"

DeleteHandler::DeleteHandler() {}

DeleteHandler::~DeleteHandler() {}

Handler::e_status DeleteHandler::handle(const Request &, Response &res,
                                        const ServerConfig &, const Locations &loc)
{
    const std::vector<std::string> &methods = loc.getAllowedMethods();
    for (size_t i = 0; i < methods.size(); ++i)
    {
        if (methods[i] == "DELETE")
        {
            buildError(res, 501);
            return (DONE);
        }
    }
    return (notAllowed(res, loc));
}
