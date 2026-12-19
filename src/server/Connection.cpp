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

#include "cgi/CgiHandler.hpp"
#include "config/ServerConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "http/response/HttpResponse.hpp"
#include "http/response/ResponseBuilder.hpp"
#include "logger/Logger.hpp"
#include "server/ConnState.hpp"
#include "server/EventType.hpp"
#include "server/Reactor.hpp"
#include <cctype>
#include <arpa/inet.h>
#include <cstddef>
#include <netinet/in.h>
#include <sstream>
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

Connection::Connection(int fd,
					   ServerConfig& config,
					   Reactor& reactor,
					   int listener_port)
	: fd_(fd), state_(READING_HEADERS), in_buffer_(), fed_(0), out_buffer_(),
	  out_sent_(0), request_parser_(config.getClientMaxBodySize()),
	  current_response_(NULL), server_config_(config), reactor_(&reactor),
	  cgi_handler_(NULL), listener_port_(listener_port),
	  last_activity_(time(NULL)), header_deadline_(0), keep_alive_(true),
	  close_after_flush_(false), cgi_pending_(false), cgi_suppress_body_(false)
{
	if (listener_port_ < 0)
	{
		listener_port_ = config.ports_.empty() ? 80 : config.ports_[0];
	}
}

Connection::~Connection()
{
	if (fd_ >= 0)
	{
		reactor_->unregisterHandler(fd_);
		close(fd_);
	}
	delete current_response_;
	delete cgi_handler_;
}

Connection::Connection(const Connection& other)
	: fd_(other.fd_), state_(other.state_), in_buffer_(other.in_buffer_),
	  fed_(other.fed_), out_buffer_(other.out_buffer_),
	  out_sent_(other.out_sent_), request_parser_(other.request_parser_),
	  current_response_(other.current_response_ != 0
							? new HttpResponse(*other.current_response_)
							: NULL),
	  server_config_(other.server_config_), reactor_(other.reactor_),
	  cgi_handler_(NULL), listener_port_(other.listener_port_),
	  last_activity_(other.last_activity_),
	  header_deadline_(other.header_deadline_), keep_alive_(other.keep_alive_),
	  close_after_flush_(other.close_after_flush_), cgi_pending_(false),
	  cgi_suppress_body_(false)
{
}

Connection& Connection::operator=(const Connection& other)
{
	if (this != &other)
	{
		fd_ = other.fd_;
		state_ = other.state_;
		in_buffer_ = other.in_buffer_;
		fed_ = other.fed_;
		out_buffer_ = other.out_buffer_;
		out_sent_ = other.out_sent_;
		request_parser_ = other.request_parser_;
		delete current_response_;
		current_response_ = NULL;
		if (other.current_response_ != 0)
		{
			current_response_ = new HttpResponse(*other.current_response_);
		}
		reactor_ = other.reactor_;
		delete cgi_handler_;
		cgi_handler_ = NULL;
		listener_port_ = other.listener_port_;
		last_activity_ = other.last_activity_;
		header_deadline_ = other.header_deadline_;
		keep_alive_ = other.keep_alive_;
		close_after_flush_ = other.close_after_flush_;
		cgi_pending_ = false;
		cgi_suppress_body_ = false;
	}
	return *this;
}

const std::string& Connection::getInBuffer() const
{
	return in_buffer_;
}

const std::string& Connection::getOutBuffer() const
{
	if (out_sent_ == 0)
	{
		return out_buffer_;
	}
	out_view_ = out_buffer_.substr(out_sent_);
	return out_view_;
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
	delete cgi_handler_;
	cgi_handler_ = NULL;
	cgi_pending_ = false;
	reactor_->unregisterHandler(fd_);
	close(fd_);
	fd_ = -1;
	state_ = CLOSED;
}

void Connection::handleReadEvent()
{
	static const std::size_t READ_CHUNK = 65536;
	char buffer[READ_CHUNK];
	ssize_t bytes_read = 0;

	if (fd_ < 0)
	{
		return;
	}
	bytes_read = recv(fd_, buffer, READ_CHUNK, 0);
	if (bytes_read <= 0)
	{
		if (out_sent_ < out_buffer_.size())
		{
			close_after_flush_ = true;
			return;
		}
		closeConnection();
		return;
	}
	in_buffer_.append(buffer, static_cast<std::size_t>(bytes_read));
	request_parser_.feed(&in_buffer_[fed_],
						 static_cast<std::size_t>(bytes_read));
	fed_ += static_cast<std::size_t>(bytes_read);
	last_activity_ = time(NULL);
	if (!cgi_pending_)
	{
		processRequest();
	}
}

void Connection::handleWriteEvent()
{
	ssize_t bytes_sent = 0;

	if (fd_ < 0)
	{
		return;
	}
	if (out_sent_ >= out_buffer_.size())
	{
		return;
	}
	bytes_sent =
		send(fd_, &out_buffer_[out_sent_], out_buffer_.size() - out_sent_, 0);
	if (bytes_sent <= 0)
	{
		closeConnection();
		return;
	}
	out_sent_ += static_cast<std::size_t>(bytes_sent);
	if (out_sent_ < out_buffer_.size())
	{
		if (out_sent_ > 4 * 1024 * 1024)
		{
			out_buffer_.erase(0, out_sent_);
			out_sent_ = 0;
		}
		return;
	}
	out_sent_ = 0;
	std::string().swap(out_buffer_);
	if (!cgi_pending_)
	{
		delete cgi_handler_;
		cgi_handler_ = NULL;
	}
	if (close_after_flush_ && !cgi_pending_)
	{
		closeConnection();
		return;
	}
	reactor_->updateEvents(fd_, READ);
	if (!cgi_pending_)
	{
		delete current_response_;
		current_response_ = NULL;
		if (!in_buffer_.empty())
		{
			processRequest();
			return;
		}
		state_ = READING_HEADERS;
	}
}

void Connection::handleTimeout()
{
	if (cgi_pending_ && cgi_handler_ != NULL)
	{
		if (cgi_handler_->isTimedOut(time(NULL)))
		{
			cgi_handler_->handleTimeout();
		}
		return;
	}
	closeConnection();
}

bool Connection::isTimedOut(time_t now) const
{
	if (fd_ < 0)
	{
		return false;
	}
	if (cgi_pending_ && cgi_handler_ != NULL)
	{
		return cgi_handler_->isTimedOut(now);
	}
	if (now - last_activity_ >= server_config_.idle_timeout_)
	{
		return true;
	}
	return header_deadline_ != 0 && now >= header_deadline_;
}

bool Connection::wantsWrite() const
{
	return out_sent_ < out_buffer_.size();
}

void Connection::queueOutput(const std::string& out_buffer)
{
	if (out_buffer.empty())
	{
		return;
	}
	if (out_buffer_.empty())
	{
		out_sent_ = 0;
	}
	out_buffer_ += out_buffer;
	if (fd_ >= 0)
	{
		reactor_->updateEvents(fd_, READ_WRITE);
	}
}

void Connection::consumeRequest(std::size_t consumed)
{
	in_buffer_.erase(0, consumed);
	request_parser_.reset();
	fed_ = 0;
	header_deadline_ = 0;
	if (in_buffer_.empty())
	{
		std::string().swap(in_buffer_);
		return;
	}
	request_parser_.feed(&in_buffer_[0], in_buffer_.size());
	fed_ = in_buffer_.size();
}

void Connection::processRequest()
{
	while (!in_buffer_.empty() && !close_after_flush_ && !cgi_pending_)
	{
		if (header_deadline_ == 0)
		{
			header_deadline_ = time(NULL) + server_config_.header_timeout_;
		}
		const bool HEAD_REQUEST =
			request_parser_.getRequest().getMethod() == "HEAD";
		setLogRequest(request_parser_.getRequest());
		if (request_parser_.headersComplete())
		{
			header_deadline_ = 0;
		}

		if (request_parser_.isError())
		{
			const int STATUS = request_parser_.errorStatus();
			HttpResponse* response = new HttpResponse();
			response->setStatus(
				STATUS, STATUS == 413 ? "Payload Too Large" : "Bad Request");
			response->setSuppressBody(HEAD_REQUEST);
			delete current_response_;
			current_response_ = response;
			std::string().swap(in_buffer_);
			fed_ = 0;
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

		state_ = DISPATCHING;
		HttpRequest& request = request_parser_.getRequest();
		keep_alive_ = shouldKeepAlive(request);
		LocationConfig* location =
			server_config_.matchLocation(request.getUri());
		const std::size_t CONSUMED = request_parser_.consumed();
		if (location != NULL && Router::isCgiRequest(request, server_config_))
		{
			delete current_response_;
			current_response_ = NULL;
			cgi_suppress_body_ = HEAD_REQUEST;
			cgi_handler_ = new CgiHandler(reactor_, this);
			if (cgi_handler_->start(request,
									*location,
									request.getHeader("host"),
									listener_port_))
			{
				consumeRequest(CONSUMED);
				if (!keep_alive_)
				{
					close_after_flush_ = true;
				}
				cgi_pending_ = true;
				state_ = RUNNING_CGI;
				return;
			}
			const int STATUS = cgi_handler_->getResponse().getStatusCode();
			delete cgi_handler_;
			cgi_handler_ = NULL;
			current_response_ = new HttpResponse(
				ResponseBuilder::buildErrorResponse(STATUS, server_config_));
			current_response_->setSuppressBody(HEAD_REQUEST);
			consumeRequest(CONSUMED);
			if (!keep_alive_)
			{
				close_after_flush_ = true;
			}
			sendResponse(*current_response_);
			if (close_after_flush_)
			{
				return;
			}
			continue;
		}

		HttpResponse* response =
			new HttpResponse(Router::route(request, server_config_));
		response->setSuppressBody(HEAD_REQUEST);
		delete current_response_;
		current_response_ = response;
		consumeRequest(CONSUMED);
		if (!keep_alive_)
		{
			close_after_flush_ = true;
		}
		sendResponse(*current_response_);
		if (close_after_flush_)
		{
			return;
		}
	}
}

void Connection::setLogRequest(const HttpRequest& request)
{
	log_method_ = request.getMethod();
	log_target_ = request.getUri();
	log_version_ = request.getVersion();
}

std::string Connection::peerAddress() const
{
	if (fd_ < 0)
	{
		return "-";
	}
	struct sockaddr_storage address;
	socklen_t length = sizeof(address);
	if (getpeername(
			fd_, reinterpret_cast<struct sockaddr*>(&address), &length) != 0)
	{
		return "-";
	}
	char buffer[INET6_ADDRSTRLEN];
	const void* source = NULL;
	if (address.ss_family == AF_INET)
	{
		source = &reinterpret_cast<struct sockaddr_in*>(&address)->sin_addr;
	}
	else if (address.ss_family == AF_INET6)
	{
		source = &reinterpret_cast<struct sockaddr_in6*>(&address)->sin6_addr;
	}
	else
	{
		return "-";
	}
	if (inet_ntop(address.ss_family, source, buffer, sizeof(buffer)) == NULL)
	{
		return "-";
	}
	return buffer;
}

void Connection::logAccess(const HttpResponse& response) const
{
	std::ostringstream line;
	line << peerAddress() << " \"" << (log_method_.empty() ? "-" : log_method_)
		 << " " << (log_target_.empty() ? "-" : log_target_) << " "
		 << (log_version_.empty() ? "-" : log_version_) << "\" "
		 << response.getStatusCode() << " " << response.getBodySize();
	Logger::debug(line.str());
}

void Connection::sendResponse(HttpResponse& response)
{
	response.setHeader("Connection", keep_alive_ ? "keep-alive" : "close");
	logAccess(response);
	state_ = WRITING_RESPONSE;
	queueOutput(response.toString());
}

void Connection::onCgiComplete(CgiHandler* handler,
							   const std::string& output,
							   bool gateway_error)
{
	if (handler != cgi_handler_ || !cgi_pending_ || fd_ < 0)
	{
		return;
	}
	cgi_pending_ = false;
	last_activity_ = time(NULL);
	delete current_response_;
	if (gateway_error)
	{
		const int STATUS = handler->getResponse().getStatusCode();
		current_response_ = new HttpResponse(
			ResponseBuilder::buildErrorResponse(STATUS, server_config_));
	}
	else
	{
		HttpResponse parsed;
		if (CgiHandler::parseOutput(output, parsed))
		{
			current_response_ = new HttpResponse(parsed);
		}
		else
		{
			current_response_ = new HttpResponse(
				ResponseBuilder::buildErrorResponse(502, server_config_));
		}
	}
	current_response_->setSuppressBody(cgi_suppress_body_);
	state_ = WRITING_RESPONSE;
	sendResponse(*current_response_);
}
