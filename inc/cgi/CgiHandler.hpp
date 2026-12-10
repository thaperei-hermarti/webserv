/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   CgiHandler.hpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:15:18 by hermarti          #+#    #+#             */
/*   Updated: 2026/10/11 14:32:02 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_CGI_CGIHANDLER_HPP
#define WEBSERV_CGI_CGIHANDLER_HPP

#include <ctime>
#include <string>
#include <sys/types.h>
#include <vector>

#include "config/LocationConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "http/response/HttpResponse.hpp"

class CgiHandler;
class IEventHandler;
class Reactor;

class ICgiResponseSink
{
  public:
	virtual ~ICgiResponseSink()
	{
	}
	virtual void onCgiComplete(CgiHandler* handler,
							   const std::string& output,
							   bool gateway_error) = 0;
};

class CgiHandler
{
  public:
	CgiHandler();
	CgiHandler(Reactor* reactor, ICgiResponseSink* sink);
	~CgiHandler();

	static bool matchesRequest(const HttpRequest& request,
							   const LocationConfig& config);
	static bool parseOutput(const std::string& output, HttpResponse& response);
	bool start(HttpRequest& request,
			   LocationConfig& config,
			   const std::string& host,
			   int listener_port);
	bool isTimedOut(time_t now) const;
	void handleTimeout();

	void buildEnv(HttpRequest& request,
				  LocationConfig& config,
				  const std::string& host,
				  int listener_port);
	std::vector<char*> toCharArray();
	const HttpResponse& getResponse() const;

  private:
	friend class CgiPipeEventHandler;

	CgiHandler(const CgiHandler&);
	CgiHandler& operator=(const CgiHandler&);

	bool execute(HttpRequest& request,
				 LocationConfig& config,
				 const std::string& host,
				 int listener_port);
	void readChildOutput();
	void writeChildInput();
	void checkChild();
	void finish();
	void fail(int status, const std::string& reason);
	void closeInput();
	void closeOutput();
	static void closeFd(int& fd);
	static std::string toUpperWithUnderscores(const std::string& str);

	pid_t pid_;
	int stdin_pipe_[2];
	int stdout_pipe_[2];
	std::vector<std::string> env_;
	std::string input_buffer_;
	std::size_t input_offset_;
	std::string output_buffer_;
	HttpResponse response_;
	time_t start_time_;
	time_t next_check_time_;
	time_t last_progress_;
	int child_status_;
	bool child_exited_;
	bool stdout_eof_;
	bool is_done_;
	bool timed_out_;
	bool gateway_error_;
	Reactor* reactor_;
	ICgiResponseSink* sink_;
	IEventHandler* input_handler_;
	IEventHandler* output_handler_;
};

#endif
