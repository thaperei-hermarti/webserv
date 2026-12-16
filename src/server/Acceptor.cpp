/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Acceptor.cpp                                       :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:21:53 by hermarti          #+#    #+#             */
/*   Updated: 2026/12/04 00:00:00 by herom-s          ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include <server/EventType.hpp>
#include "server/Reactor.hpp"
#include "server/Acceptor.hpp"
#include "server/Connection.hpp"
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <iostream>
#include <netdb.h>
#include <netinet/in.h>
#include <sstream>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

Acceptor::Acceptor(const std::string& host,
				   int port,
				   ServerConfig& config,
				   Reactor& reactor)
	: listen_fd_(-1), port_(port), spare_fd_(-1), last_emfile_log_(0),
	  config_(&config), reactor_(&reactor)
{
	std::ostringstream os;
	struct addrinfo hints;
	struct addrinfo* result = NULL;
	int rc = 0;
	int option = 1;
	int flags = 0;

	hints.ai_flags = AI_PASSIVE;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = 0;
	hints.ai_addrlen = 0;
	hints.ai_addr = NULL;
	hints.ai_canonname = NULL;
	hints.ai_next = NULL;
	os << port;
	rc = getaddrinfo(host.c_str(), os.str().c_str(), &hints, &result);
	if (rc != 0)
	{
		std::cerr << "server:error:getaddrinfo:" << gai_strerror(rc) << '\n';
		return;
	}
	for (struct addrinfo* ai = result; ai != NULL; ai = ai->ai_next)
	{

		listen_fd_ = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (listen_fd_ < 0)
		{
			std::cerr << "server:error:socket:" << strerror(errno) << '\n';
			continue;
		}
		if (setsockopt(listen_fd_,
					   SOL_SOCKET,
					   SO_REUSEADDR,
					   &option,
					   sizeof(option)) != 0)
		{
			std::cerr << "server:error:setsockopt:" << strerror(errno) << '\n';
			close(listen_fd_);
			listen_fd_ = -1;
			continue;
		}
		if (bind(listen_fd_, ai->ai_addr, ai->ai_addrlen) == 0)
		{
			break;
		}
		std::cerr << "server:error:bind:" << strerror(errno) << '\n';
		close(listen_fd_);
		listen_fd_ = -1;
	}
	freeaddrinfo(result);
	if (listen_fd_ < 0)
	{
		std::cerr << "server:error:bind:unable to bind " << host << ':' << port
				  << '\n';
		return;
	}
	if (listen(listen_fd_, SOMAXCONN) != 0)
	{
		std::cerr << "server:error:listen:" << strerror(errno) << '\n';
		close(listen_fd_);
		listen_fd_ = -1;
		return;
	}
	flags = fcntl(listen_fd_, F_GETFL, 0);
	if (flags == -1 || fcntl(listen_fd_, F_SETFL, flags | O_NONBLOCK) == -1 ||
		fcntl(listen_fd_, F_SETFD, FD_CLOEXEC) == -1)
	{
		std::cerr << "server:error:fcntl:" << strerror(errno) << '\n';
		close(listen_fd_);
		listen_fd_ = -1;
		return;
	}
	spare_fd_ = open("/dev/null", O_RDONLY);
	reactor_->registerHandler(this, READ);
}

Acceptor::~Acceptor()
{
	if (listen_fd_ >= 0)
	{
		close(listen_fd_);
	}
	if (spare_fd_ >= 0)
	{
		close(spare_fd_);
	}
	listen_fd_ = -1;
	spare_fd_ = -1;
}

Acceptor::Acceptor(const Acceptor& other)
	: listen_fd_(other.listen_fd_), port_(other.port_),
	  spare_fd_(other.spare_fd_), last_emfile_log_(other.last_emfile_log_),
	  config_(other.config_), reactor_(other.reactor_)
{
}

Acceptor& Acceptor::operator=(const Acceptor& other)
{
	if (this != &other)
	{
		listen_fd_ = other.listen_fd_;
		port_ = other.port_;
		spare_fd_ = other.spare_fd_;
		last_emfile_log_ = other.last_emfile_log_;
		config_ = other.config_;
		reactor_ = other.reactor_;
	}
	return *this;
}

int Acceptor::getFd() const
{
	return listen_fd_;
}

void Acceptor::handleReadEvent()
{
	acceptNewClient();
}

void Acceptor::handleWriteEvent()
{
}

void Acceptor::handleTimeout()
{
}

void Acceptor::acceptNewClient()
{
	if (listen_fd_ < 0)
	{
		return;
	}
	while (true)
	{
		struct sockaddr_storage address;
		socklen_t length = sizeof(address);
		int client_fd = accept(
			listen_fd_, reinterpret_cast<struct sockaddr*>(&address), &length);
		if (client_fd < 0)
		{
			if (errno == EINTR)
			{
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK)
			{
				return;
			}
			if (errno == EMFILE || errno == ENFILE)
			{
				dropOnePendingClient();
				return;
			}
			std::cerr << "server:error:accept:" << strerror(errno) << '\n';
			return;
		}
		int flags = fcntl(client_fd, F_GETFL, 0);
		if (flags == -1 ||
			fcntl(client_fd, F_SETFL, flags | O_NONBLOCK) == -1 ||
			fcntl(client_fd, F_SETFD, FD_CLOEXEC) == -1)
		{
			std::cerr << "server:error:fcntl:" << strerror(errno) << '\n';
			close(client_fd);
			continue;
		}
		reactor_->registerOwnedHandler(
			new Connection(client_fd, *config_, *reactor_, port_), READ);
	}
}

// Under EMFILE the listening socket stays readable, so every epoll pass would
// log and return without accepting. Freeing the reserved descriptor lets one
// pending client be accepted and dropped, which drains the backlog instead of
// spinning on a full file table.
void Acceptor::dropOnePendingClient()
{
	struct sockaddr_storage address;
	socklen_t length = sizeof(address);
	int client_fd = -1;

	if (spare_fd_ >= 0)
	{
		close(spare_fd_);
		spare_fd_ = -1;
	}
	client_fd = accept(
		listen_fd_, reinterpret_cast<struct sockaddr*>(&address), &length);
	if (client_fd >= 0)
	{
		close(client_fd);
	}
	spare_fd_ = open("/dev/null", O_RDONLY);
	const time_t now = time(NULL);
	if (now != last_emfile_log_)
	{
		std::cerr << "server:error:accept:" << strerror(EMFILE)
				  << " (dropped a pending connection)\n";
		last_emfile_log_ = now;
	}
}
