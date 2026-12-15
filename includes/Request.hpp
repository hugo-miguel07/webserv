#ifndef REQUEST_HPP
#define REQUEST_HPP
#include <string>
#include <sstream>
#include <map>
#include <vector>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <vector>

#include "ServerConfig.hpp"
#include "Client.hpp"

class Request: public Client {
    private:
        std::string                         _TransferMethod;
        int                                 _nextRequestBytes;
        size_t                              _contentLen;
        bool                                _finisedHeader;
        bool                                _hasContent;
        bool                                _hasTransferEncoding;
        size_t                              _headerSearchOffset;
        size_t                              _bodyStart;
        enum ChunkState { CHUNK_SIZE, CHUNK_DATA, CHUNK_TRAILERS, CHUNK_DONE };
        ChunkState                          _chunkState;
        size_t                              _chunkPosition;
        size_t                              _chunkSize;
        size_t                              _chunkTotal;
        ServerConfig                        _server;
        std::string                         _serverName;
        std::map<std::string, std::string>  _requestLine;

        std::vector<ServerConfig>   _parsedServers;

    public:

        std::string method;
        std::string path;
        std::string query;
        std::string version;
        std::string body;
        std::map<std::string, std::string> headers;

        Request();
        Request(std::vector<ServerConfig> parsed_server);
        ~Request();
        bool    getHasContentStatus();
        bool    getTransferEncodingStatus();
        size_t  getContentLength() const;
        std::string getHeader(const std::string &name) const;
        const ServerConfig &getServerConfig() const;

        bool    checkHeader(const std::string& requestBuffer);
        void    readingBody(const std::string& requestBuffer);
        bool    checkingBody_framing(const std::string& requestBuffer);
        bool    checkingBody_chuncked(const std::string& requestBuffer,
                                     size_t maxBodySize = static_cast<size_t>(-1));

        void    start_parsing(std::string& requestBuffer);
        void    QueryParsing(std::string requestTarget);
        void    RequestLineParsing(const std::string& requestBuffer);
        void    MethodParsing(std::string method);
        void    HeadersToMap(const std::string& requestBuffer);
        void    parseBody(std::string& buffer);
        void    HostParsing(std::string value);
        void    parseChunkedBody(const std::string& buffer, size_t pos);
};

std::string trim(const std::string &str);

#endif
