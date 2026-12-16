/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Connection.cpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:22:09 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:22:10 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/Connection.hpp"

#include "cgi/CgiHandler.hpp"
#include "config/ServerConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "http/response/HttpResponse.hpp"
#include "http/response/ResponseBuilder.hpp"
#include "server/ConnState.hpp"
#include "server/EventType.hpp"
#include "server/Reactor.hpp"
#include <cstddef>
#include <string>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/types.h>

Connection::Connection(int fd,
					   ServerConfig& config,
					   Reactor& reactor,
					   int listener_port)
	: fd_(fd), state_(READING_HEADERS), in_buffer_(), fed_(0), out_buffer_(),
	  out_sent_(0), request_parser_(config.getClientMaxBodySize()),
	  current_response_(NULL), server_config_(config), reactor_(&reactor),
	  cgi_handler_(NULL), listener_port_(listener_port),
	  last_activity_(time(NULL)), keep_alive_(false), cgi_pending_(false),
	  cgi_suppress_body_(false)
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
	  last_activity_(other.last_activity_), keep_alive_(other.keep_alive_),
	  cgi_pending_(false), cgi_suppress_body_(false)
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
		keep_alive_ = other.keep_alive_;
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
	reactor_->updateEvents(fd_, READ);
	if (!cgi_pending_)
	{
		delete cgi_handler_;
		cgi_handler_ = NULL;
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
	return now - last_activity_ >= server_config_.idle_timeout_;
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

void Connection::processRequest()
{
	if (in_buffer_.empty() || cgi_pending_)
	{
		return;
	}

	const bool HEAD_REQUEST =
		request_parser_.getRequest().getMethod() == "HEAD";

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
		sendResponse(*current_response_);
		return;
	}

	if (!request_parser_.isComplete())
	{
		return;
	}

	state_ = DISPATCHING;
	HttpRequest& request = request_parser_.getRequest();
	LocationConfig* location = server_config_.matchLocation(request.getUri());
	const std::size_t CONSUMED = request_parser_.consumed();
	if (location != NULL && Router::isCgiRequest(request, server_config_))
	{
		delete current_response_;
		current_response_ = NULL;
		cgi_suppress_body_ = HEAD_REQUEST;
		cgi_handler_ = new CgiHandler(reactor_, this);
		if (cgi_handler_->start(
				request, *location, request.getHeader("host"), listener_port_))
		{
			in_buffer_.erase(0, CONSUMED);
			request_parser_.reset();
			fed_ = 0;
			if (in_buffer_.empty())
			{
				std::string().swap(in_buffer_);
			}
			if (!in_buffer_.empty())
			{
				request_parser_.feed(&in_buffer_[0], in_buffer_.size());
				fed_ = in_buffer_.size();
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
		in_buffer_.erase(0, CONSUMED);
		request_parser_.reset();
		fed_ = 0;
		if (in_buffer_.empty())
		{
			std::string().swap(in_buffer_);
		}
		if (!in_buffer_.empty())
		{
			request_parser_.feed(&in_buffer_[0], in_buffer_.size());
			fed_ = in_buffer_.size();
		}
		sendResponse(*current_response_);
		return;
	}

	HttpResponse* response =
		new HttpResponse(Router::route(request, server_config_));
	response->setSuppressBody(HEAD_REQUEST);
	delete current_response_;
	current_response_ = response;
	in_buffer_.erase(0, CONSUMED);
	request_parser_.reset();
	fed_ = 0;
	if (in_buffer_.empty())
	{
		std::string().swap(in_buffer_);
	}
	if (!in_buffer_.empty())
	{
		request_parser_.feed(&in_buffer_[0], in_buffer_.size());
		fed_ = in_buffer_.size();
	}
	sendResponse(*current_response_);
}

void Connection::sendResponse(HttpResponse& response)
{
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
