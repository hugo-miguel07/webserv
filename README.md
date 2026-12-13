*This project has been created as part of the 42 curriculum by htavares, antabord, klino-an*

# webserv

## Description

webserv is a HTTP/1.1 server written in C++98. It is the 42 project that builds a
web server from scratch, with no external library. The goal is to understand how
a real server works: sockets, HTTP messages, configuration files and CGI.

The server is one process with one `poll()` loop. All sockets are non-blocking,
so one client can never block the others.

Main features:

- One or more `server` blocks in a configuration file, each with `listen`,
  `server_name`, `root`, `index`, `client_max_body_size` and `error_page`.
- `location` blocks. A request goes to the location with the longest matching
  prefix. A location can set its own methods, root, index, autoindex, body size,
  redirects (`return`), upload folder and CGI settings.
- Methods: `GET`, `POST`, `DELETE`. Other methods get `405`.
- Static files with the right `Content-Type`.
- Directory listing (autoindex) and an index file per directory.
- File upload with `POST` to an `upload_store` folder.
- File deletion with `DELETE` and a query string.
- HTTP redirects (`301`) and custom error pages.
- CGI with `fork()` and `execve()` for scripts with a configured extension.
- Request body limits, chunked bodies, and correct error codes (`400`, `404`,
  `403`, `405`, `413`, `500`).

The `www/` folder holds the demo site. It has an upload page and a page to view
and delete the uploaded files.

## Instructions

### Requirements

- Linux or macOS
- A C++ compiler (`c++` or `clang++`)
- `make`

### Compilation

```sh
make
```

The binary is `./webserv` at the root of the repository.

Other targets:

```sh
make clean    # remove object files
make fclean   # remove object files and the binary
make re       # fclean then all
```

The code compiles with `-Wall -Wextra -Werror -std=c++98`.

### Execution

The server needs one configuration file as argument:

```sh
./webserv configurations/config.config
```

This file starts two servers on ports `8080` and `8081`. Use a browser or curl:

```sh
curl -i http://localhost:8081/
curl -i http://localhost:8080/uploads/
```

Stop the server with `Ctrl+C`.

Other configuration files:

- `configurations/tester.config`: the setup used for the 42 tester (port 8081).
- `configurations/config1.config`: a minimal example.

The server prints an error and exits if the file is missing, if the file is not
valid, or if no `root` is set.

### Configuration example

```conf
server {
    listen 8081;
    server_name localhost;
    root www;
    index index.html;
    client_max_body_size 9M;

    location / {
        allow_methods GET;
        index index.html;
    }

    location /upload {
        allow_methods POST;
        upload_store www/uploads;
    }

    location /uploads {
        root www;
        allow_methods GET DELETE;
        autoindex on;
    }

    location /cgi-bin {
        allow_methods GET POST;
        root www;
        cgi_extension .py;
        cgi_path /usr/bin/python3;
    }
}
```

## Resources

### References

- RFC 7230 to RFC 7235: HTTP/1.1 message syntax, methods and status codes.
- RFC 3875: the CGI/1.1 specification.
- cppreference.com: C++98 standard library.
- Linux manual pages: `socket(2)`, `bind(2)`, `listen(2)`, `accept(2)`,
  `poll(2)`, `recv(2)`, `send(2)`, `fork(2)`, `execve(2)`, `dup2(2)`.
- Beej's Guide to Network Programming: sockets tutorial.
- nginx documentation: configuration syntax and `autoindex` behaviour.
- Python documentation: `http.server` CGI variables.
- 42 `webserv` subject and the community tester used to check the results.

### AI usage

AI was used as a helper, not as an author of the project. The students wrote the
architecture, the code and the configuration parser.

AI was used for these tasks:

- Explaining HTTP details (chunked bodies, `Connection: close`, status codes).
- Help with debugging: the path check for directories without an index file,
  the CGI output parsing, and the upload and delete flows.
- Review of the configuration parser and of the `poll()` loop for edge cases.
- Writing and updating the project documentation (`README.md` and the handler
  notes).
- Building small test scripts to send requests to the server.

Every suggestion was read, tested and adapted by the students. All code in the
repository was compiled and checked by the students.
