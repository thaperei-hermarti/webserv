/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Connection.hpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:17:10 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:17:11 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_SERVER_CONNECTION_HPP
#define WEBSERV_SERVER_CONNECTION_HPP

#include <cstddef>
#include <ctime>
#include <string>

#include "cgi/CgiHandler.hpp"
#include "cgi/ICgiResponseSink.hpp"
#include "parser/request/HttpRequestParser.hpp"
#include "server/ConnState.hpp"
#include "server/IEventHandler.hpp"
#include "server/Router.hpp"

class Reactor;
struct ServerConfig;

class Connection : public IEventHandler, public ICgiResponseSink
{
  public:
	Connection(int fd,
			   ServerConfig& config,
			   Reactor& reactor,
			   int listener_port = -1);
	~Connection();
	Connection(const Connection& other);
	Connection& operator=(const Connection& other);

	const std::string& getInBuffer() const;
	const std::string& getOutBuffer() const;
	int getFd() const;
	ConnState getState() const;
	const HttpResponse* getCurrentResponse() const;
	void handleReadEvent();
	void handleWriteEvent();
	void handleTimeout();
	bool isTimedOut(time_t now) const;
	bool wantsWrite() const;
	void queueOutput(const std::string& out_buffer);
	void onCgiComplete(CgiHandler* handler,
					   const std::string& output,
					   bool gateway_error);

  private:
	void closeConnection();
	void processRequest();
	void setLogRequest(const HttpRequest& request);
	void logAccess(const HttpResponse& response) const;
	std::string peerAddress() const;
	void consumeRequest(std::size_t consumed);
	void sendResponse(HttpResponse& response);

	int fd_;
	ConnState state_;
	std::string in_buffer_;
	std::size_t fed_;
	std::string out_buffer_;
	std::size_t out_sent_;
	mutable std::string out_view_;
	HttpRequestParser request_parser_;
	HttpResponse* current_response_;
	ServerConfig& server_config_;
	Reactor* reactor_;
	CgiHandler* cgi_handler_;
	int listener_port_;
	time_t last_activity_;
	time_t header_deadline_;
	bool keep_alive_;
	bool close_after_flush_;
	bool cgi_pending_;
	bool cgi_suppress_body_;
	std::string log_method_;
	std::string log_target_;
	std::string log_version_;
};

#endif
