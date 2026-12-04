/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Connection.hpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:17:10 by hermarti          #+#    #+#             */
/*   Updated: 2026/12/04 00:00:00 by herom-s          ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_SERVER_CONNECTION_HPP
#define WEBSERV_SERVER_CONNECTION_HPP

#include <ctime>
#include <string>

#include "parser/request/HttpRequestParser.hpp"
#include "server/ConnState.hpp"
#include "server/IEventHandler.hpp"
#include "server/Router.hpp"

class CgiHandler;
class HttpRequest;
class HttpResponse;
class Reactor;
struct ServerConfig;

class Connection : public IEventHandler
{
  public:
	Connection(int fd, ServerConfig& config, Reactor& reactor);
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

  private:
	void closeConnection();
	void processRequest();
	void sendResponse(HttpResponse& response);

	int fd_;
	ConnState state_;
	std::string in_buffer_;
	std::string out_buffer_;
	HttpRequestParser request_parser_;
	HttpRequest* current_request_;
	HttpResponse* current_response_;
	ServerConfig& server_config_;
	Reactor* reactor_;
	Router router_;
	CgiHandler* cgi_handler_;
	time_t last_activity_;
	time_t header_deadline_;
	bool keep_alive_;
	bool close_after_flush_;
};

#endif
