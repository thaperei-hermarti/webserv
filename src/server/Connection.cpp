/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Connection.cpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:22:09 by hermarti          #+#    #+#             */
/*   Updated: 2026/12/04 00:00:00 by herom-s          ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/Connection.hpp"

#include "http/response/HttpResponse.hpp"
#include "server/EventType.hpp"
#include "server/ConnState.hpp"
#include "server/Reactor.hpp"
#include "cgi/CgiHandler.hpp"
#include "config/ServerConfig.hpp"
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <string>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/types.h>

static std::string lowercase(const std::string& value)
{
	std::string lower = value;
	for (std::size_t i = 0; i < lower.size(); ++i)
	{
		lower[i] = static_cast<char>(
			std::tolower(static_cast<unsigned char>(lower[i])));
	}
	return lower;
}

// Connection is a comma-separated list of tokens; compare each one exactly.
static bool connectionHeaderHasToken(const std::string& value,
									 const std::string& token)
{
	const std::string lower = lowercase(value);
	std::size_t start = 0;

	while (start < lower.size())
	{
		const std::size_t comma = lower.find(',', start);
		const std::string part = lower.substr(
			start,
			comma == std::string::npos ? std::string::npos : comma - start);
		const std::size_t first = part.find_first_not_of(" \t");
		const std::size_t last = part.find_last_not_of(" \t");
		if (first != std::string::npos &&
			part.substr(first, last - first + 1) == token)
		{
			return true;
		}
		if (comma == std::string::npos)
		{
			break;
		}
		start = comma + 1;
	}
	return false;
}

static bool shouldKeepAlive(const HttpRequest& request)
{
	const std::string& connection = request.getHeader("connection");

	if (connectionHeaderHasToken(connection, "close"))
	{
		return false;
	}
	if (request.getVersion() == "HTTP/1.1")
	{
		return true;
	}
	return connectionHeaderHasToken(connection, "keep-alive");
}

Connection::Connection(int fd, ServerConfig& config, Reactor& reactor)
	: fd_(fd), state_(READING_HEADERS),
	  request_parser_(config.getClientMaxBodySize()), current_request_(NULL),
	  current_response_(NULL), server_config_(config), reactor_(&reactor),
	  router_(), cgi_handler_(NULL), last_activity_(time(NULL)),
	  header_deadline_(0), keep_alive_(true), close_after_flush_(false)
{
}

Connection::~Connection()
{
	if (fd_ >= 0)
	{
		close(fd_);
	}
	delete current_response_;
	delete cgi_handler_;
}

Connection::Connection(const Connection& other)
	: fd_(other.fd_), state_(other.state_), in_buffer_(other.in_buffer_),
	  out_buffer_(other.out_buffer_), request_parser_(other.request_parser_),
	  current_request_(other.current_request_),
	  current_response_(other.current_response_
							? new HttpResponse(*other.current_response_)
							: NULL),
	  server_config_(other.server_config_), reactor_(other.reactor_),
	  router_(other.router_), cgi_handler_(other.cgi_handler_),
	  last_activity_(other.last_activity_),
	  header_deadline_(other.header_deadline_), keep_alive_(other.keep_alive_),
	  close_after_flush_(other.close_after_flush_)
{
}

Connection& Connection::operator=(const Connection& other)
{
	if (this != &other)
	{
		fd_ = other.fd_;
		state_ = other.state_;
		in_buffer_ = other.in_buffer_;
		out_buffer_ = other.out_buffer_;
		request_parser_ = other.request_parser_;
		current_request_ = other.current_request_;
		delete current_response_;
		current_response_ = NULL;
		if (other.current_response_)
		{
			current_response_ = new HttpResponse(*other.current_response_);
		}
		reactor_ = other.reactor_;
		router_ = other.router_;
		cgi_handler_ = other.cgi_handler_;
		last_activity_ = other.last_activity_;
		header_deadline_ = other.header_deadline_;
		keep_alive_ = other.keep_alive_;
		close_after_flush_ = other.close_after_flush_;
	}
	return *this;
}

const std::string& Connection::getInBuffer() const
{
	return in_buffer_;
}

const std::string& Connection::getOutBuffer() const
{
	return out_buffer_;
}

int Connection::getFd() const
{
	return fd_;
}

ConnState Connection::getState() const
{
	return state_;
}

const HttpResponse* Connection::getCurrentResponse() const
{
	return current_response_;
}

void Connection::closeConnection()
{
	if (fd_ < 0)
	{
		return;
	}
	reactor_->unregisterHandler(fd_);
	close(fd_);
	fd_ = -1;
	state_ = CLOSED;
}

void Connection::handleReadEvent()
{
	static const std::size_t READ_CHUNK = 8192;
	char buffer[READ_CHUNK];
	ssize_t bytes_read = 0;

	if (fd_ < 0)
	{
		return;
	}
	bytes_read = recv(fd_, buffer, READ_CHUNK, 0);
	if (bytes_read < 0)
	{
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
		{
			return;
		}
		closeConnection();
		return;
	}
	if (bytes_read == 0)
	{
		if (!out_buffer_.empty())
		{
			close_after_flush_ = true;
			return;
		}
		closeConnection();
		return;
	}
	in_buffer_.append(buffer, bytes_read);
	last_activity_ = time(NULL);
	processRequest();
}

void Connection::handleWriteEvent()
{
	ssize_t bytes_sent = 0;

	if (fd_ < 0)
	{
		return;
	}
	if (out_buffer_.empty())
	{
		return;
	}
	bytes_sent = send(fd_, &out_buffer_[0], out_buffer_.size(), 0);
	if (bytes_sent < 0)
	{
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
		{
			return;
		}
		closeConnection();
		return;
	}
	if (bytes_sent == 0)
	{
		closeConnection();
		return;
	}
	out_buffer_.erase(0, static_cast<std::string::size_type>(bytes_sent));
	if (!out_buffer_.empty())
	{
		return;
	}
	if (close_after_flush_)
	{
		closeConnection();
		return;
	}
	reactor_->updateEvents(fd_, READ);
}

void Connection::handleTimeout()
{
	closeConnection();
}

bool Connection::isTimedOut(time_t now) const
{
	if (fd_ < 0)
	{
		return false;
	}
	if (now - last_activity_ >= server_config_.idle_timeout_)
	{
		return true;
	}
	return header_deadline_ != 0 && now >= header_deadline_;
}

bool Connection::wantsWrite() const
{
	return !out_buffer_.empty();
}

void Connection::queueOutput(const std::string& out_buffer)
{
	if (out_buffer.empty())
	{
		return;
	}
	out_buffer_ += out_buffer;
	if (fd_ >= 0)
	{
		reactor_->updateEvents(fd_, READ_WRITE);
	}
}

void Connection::processRequest()
{
	while (!in_buffer_.empty() && !close_after_flush_)
	{
		if (header_deadline_ == 0)
		{
			header_deadline_ = time(NULL) + server_config_.header_timeout_;
		}
		request_parser_.reset();
		request_parser_.feed(&in_buffer_[0], in_buffer_.size());

		if (request_parser_.headersComplete())
		{
			header_deadline_ = 0;
		}

		if (request_parser_.isError())
		{
			const int status = request_parser_.errorStatus();
			HttpResponse* response = new HttpResponse();
			response->setStatus(
				status, status == 413 ? "Payload Too Large" : "Bad Request");
			delete current_response_;
			current_response_ = response;
			in_buffer_.clear();
			request_parser_.reset();
			header_deadline_ = 0;
			keep_alive_ = false;
			close_after_flush_ = true;
			sendResponse(*current_response_);
			return;
		}

		if (!request_parser_.isComplete())
		{
			return;
		}

		HttpRequest& request = request_parser_.getRequest();
		keep_alive_ = shouldKeepAlive(request);
		HttpResponse* response =
			new HttpResponse(router_.route(request, server_config_));
		delete current_response_;
		current_response_ = response;
		in_buffer_.erase(0, request_parser_.consumed());
		request_parser_.reset();
		header_deadline_ = 0;
		if (!keep_alive_)
		{
			close_after_flush_ = true;
		}
		sendResponse(*current_response_);
	}
}

void Connection::sendResponse(HttpResponse& response)
{
	response.setHeader("Connection", keep_alive_ ? "keep-alive" : "close");
	queueOutput(response.toString());
}
