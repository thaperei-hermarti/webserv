/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   CgiHandler.cpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:20:30 by hermarti          #+#    #+#             */
/*   Updated: 2026/10/12 16:55:01 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "logger/Logger.hpp"
#include "cgi/CgiHandler.hpp"
#include "server/Reactor.hpp"
#include <cctype>
#include <fcntl.h>
#include <signal.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <iostream>
#include <cerrno>

CgiHandler::CgiHandler() : pid_(-1), start_time_(0), is_done_(false)
{
	stdin_pipe_[0] = stdin_pipe_[1] = -1;
	stdout_pipe_[0] = stdout_pipe_[1] = -1;
	if (pipe(stdin_pipe_) < 0)
	{
		Logger::error("Stdin pipe");
		return;
	}
	if (pipe(stdout_pipe_) < 0)
	{
		Logger::error("Stdout pipe");
		closeFd(stdin_pipe_[0]);
		closeFd(stdin_pipe_[1]);
	}
}

CgiHandler::CgiHandler(Reactor* reactor) : pid_(-1), reactor_(reactor)
{
	stdin_pipe_[0] = stdin_pipe_[1] = -1;
	stdout_pipe_[0] = stdout_pipe_[1] = -1;
	if (pipe(stdin_pipe_) < 0)
	{
		Logger::error("Stdin pipe");
		return;
	}
	if (pipe(stdout_pipe_) < 0)
	{
		Logger::error("Stdout pipe");
		closeFd(stdin_pipe_[0]);
		closeFd(stdin_pipe_[1]);
	}
}

CgiHandler::~CgiHandler()
{
	if (pid_ > 0)
	{
		kill(pid_, SIGTERM);
		waitpid(pid_, NULL, 0);
	}
	closeFd(stdin_pipe_[0]);
	closeFd(stdin_pipe_[1]);
	closeFd(stdout_pipe_[0]);
	closeFd(stdout_pipe_[1]);
}

CgiHandler::CgiHandler(const CgiHandler& other)
	: pid_(other.pid_), env_(other.env_), input_buffer_(other.input_buffer_),
	  output_buffer_(other.output_buffer_)
{
	stdin_pipe_[0] = other.stdin_pipe_[0];
	stdin_pipe_[1] = other.stdin_pipe_[1];
	stdout_pipe_[0] = other.stdout_pipe_[0];
	stdout_pipe_[1] = other.stdout_pipe_[1];
}

CgiHandler& CgiHandler::operator=(const CgiHandler& other)
{
	if (this != &other)
	{
		pid_ = other.pid_;
		stdin_pipe_[0] = other.stdin_pipe_[0];
		stdin_pipe_[1] = other.stdin_pipe_[1];
		stdout_pipe_[0] = other.stdout_pipe_[0];
		stdout_pipe_[1] = other.stdout_pipe_[1];
		env_ = other.env_;
		input_buffer_ = other.input_buffer_;
		output_buffer_ = other.output_buffer_;
		reactor_ = other.reactor_;
	}
	return *this;
}

int CgiHandler::getFd() const
{
	return stdout_pipe_[0];
}

void CgiHandler::handleReadEvent()
{
	char buffer[4096];
	ssize_t bytes_read = read(stdout_pipe_[0], buffer, sizeof(buffer));
	if (bytes_read > 0)
	{
		output_buffer_.append(buffer, bytes_read);
	}
	else if (bytes_read == 0)
	{
		if (reactor_ != NULL)
			reactor_->unregisterHandler(stdout_pipe_[0]);
		closeFd(stdout_pipe_[0]);
		waitpid(pid_, NULL, 0);
		pid_ = -1;
		is_done_ = true;
	}
}

void CgiHandler::handleWriteEvent()
{
	if (input_buffer_.empty())
	{
		if (reactor_ != NULL)
			reactor_->unregisterHandler(stdin_pipe_[1]);
		closeFd(stdin_pipe_[1]);
		return;
	}
	ssize_t bytes_written =
		write(stdin_pipe_[1], input_buffer_.c_str(), input_buffer_.size());
	if (bytes_written > 0)
	{
		input_buffer_.erase(0, bytes_written);
	}
	if (input_buffer_.empty())
	{
		if (reactor_ != NULL)
			reactor_->unregisterHandler(stdin_pipe_[1]);
		closeFd(stdin_pipe_[1]);
	}
}

void CgiHandler::handleTimeout()
{
	if (!is_done_ && difftime(time(NULL), start_time_) > TIMEOUT_CGI)
	{
		kill(pid_, SIGKILL);
		int status;
		waitpid(pid_, &status, 0);
		is_done_ = true;
	}
}

bool CgiHandler::wantsWrite() const
{
	return false;
}

HttpResponse CgiHandler::handle(HttpRequest& request, LocationConfig& config)
{
	input_buffer_ = request.getBody();
	output_buffer_.clear();
	is_done_ = false;
	if (!execute(request, config))
	{
		response_.setHeader("Content-Type", "text/plain");
		response_.setBody("It was not possible to execute the cgi");
		return response_;
	}
	if (reactor_ != NULL)
	{
		reactor_->registerHandler(this, WRITE);
		reactor_->registerHandler(this, READ);
	}
	response_.setStatus(200, "OK");
	response_.setBody(output_buffer_);
	return response_;
}

bool CgiHandler::execute(HttpRequest& request, LocationConfig& config)
{
	std::string path = request.getUri();
	std::size_t query = path.find('?');
	path = path.substr(0, query);
	std::size_t extension = path.rfind('.');
	if (extension == std::string::npos)
	{
		Logger::warning("No extension");
		response_.setStatus(400, "Invalid request");
		return false;
	}
	std::map<std::string, std::string>::const_iterator interpreter =
		config.cgi_extensions_.find(path.substr(extension));
	if (interpreter == config.cgi_extensions_.end())
	{
		Logger::warning("No interpreter for cgi");
		response_.setStatus(404, "Not found");
		return false;
	}
	std::string script = config.root_ + path;
	pid_ = fork();
	if (pid_ < 0)
	{
		Logger::error("Forking process");
		response_.setStatus(500, "Internal Server Error");
		return false;
	}
	if (pid_ == 0)
	{
		dup2(stdin_pipe_[0], STDIN_FILENO);
		dup2(stdout_pipe_[1], STDOUT_FILENO);
		closeFd(stdin_pipe_[0]);
		closeFd(stdin_pipe_[1]);
		closeFd(stdout_pipe_[0]);
		closeFd(stdout_pipe_[1]);

		buildEnv(request, config);
		std::vector<char*> envp = toCharArray();
		char* argv[3];
		argv[0] = const_cast<char*>(interpreter->second.c_str());
		argv[1] = const_cast<char*>(script.c_str());
		argv[2] = NULL;
		execve(argv[0], argv, &envp[0]);
		_exit(127);
	}
	closeFd(stdin_pipe_[0]);
	closeFd(stdout_pipe_[1]);
	int flags = fcntl(stdin_pipe_[1], F_GETFL, 0);
	fcntl(stdin_pipe_[1], F_SETFL, flags | O_NONBLOCK);
	flags = fcntl(stdout_pipe_[0], F_GETFL, 0);
	fcntl(stdout_pipe_[0], F_SETFL, flags | O_NONBLOCK);
	return true;
}

std::string CgiHandler::toUpperWithUnderscores(const std::string& str)
{
	std::string normalized_str(str);
	for (std::size_t i = 0; i < normalized_str.size(); ++i)
	{
		normalized_str[i] = static_cast<char>(
			toupper(static_cast<unsigned char>(normalized_str[i])));
	}
	for (std::size_t i = normalized_str.find('-'); i != std::string::npos;
		 i = normalized_str.find('-'))
	{
		normalized_str[i] = '_';
	}
	return normalized_str;
}

void CgiHandler::buildEnv(HttpRequest& request, LocationConfig& config)
{
	env_.clear();
	const std::string& uri = request.getUri();
	std::size_t question_mark = uri.find('?');
	env_.push_back("REQUEST_METHOD=" + request.getMethod());
	env_.push_back("QUERY_STRING=" + (question_mark != std::string::npos
										  ? uri.substr(question_mark + 1)
										  : ""));
	env_.push_back("SERVER_PROTOCOL=HTTP/1.1");
	env_.push_back("SERVER_SOFTWARE=webserv/1.0");
	env_.push_back("GATEWAY_INTERFACE=CGI/1.1");

	std::size_t pos_path_info = uri.find('/', uri.find('.'));
	std::string script_name = uri.substr(
		0,
		(pos_path_info != std::string::npos ? pos_path_info : question_mark));
	std::string path_info;
	if (pos_path_info != std::string::npos)
	{
		path_info = uri.substr(pos_path_info, question_mark - pos_path_info);
	}
	env_.push_back("PATH_INFO=" + path_info);
	env_.push_back("PATH_TRANSLATED=" +
				   (!path_info.empty() ? config.root_ + path_info : ""));
	env_.push_back("SCRIPT_NAME=" + script_name);
	env_.push_back("SCRIPT_FILENAME=" + config.root_ + script_name);

	std::string host = request.getHeader("host");
	std::size_t colon = host.find(':');
	env_.push_back("SERVER_NAME=" + host.substr(0, colon));
	env_.push_back("SERVER_PORT=" + host.substr(colon + 1, host.size()));

	if (request.getMethod() == "POST")
	{
		std::string content_type = request.getHeader("content-type");
		if (!content_type.empty())
		{
			env_.push_back("CONTENT_TYPE=" + content_type);
		}

		std::ostringstream length_stream;
		length_stream << request.getBody().size();
		env_.push_back("CONTENT_LENGTH=" + length_stream.str());
	}
	for (std::map<std::string, std::string>::const_iterator it =
			 request.getHeaders().begin();
		 it != request.getHeaders().end();
		 ++it)
	{
		std::string key = "HTTP_" + toUpperWithUnderscores(it->first);
		env_.push_back(key + "=" + it->second);
	}
}

std::vector<char*> CgiHandler::toCharArray()
{
	std::vector<char*> result;
	result.reserve(env_.size());

	for (std::size_t i = 0; i < env_.size(); ++i)
	{
		result.push_back(const_cast<char*>(env_[i].c_str()));
	}
	result.push_back(NULL);
	return result;
}

void CgiHandler::closeFd(int& fd)
{
	if (fd >= 0)
	{
		close(fd);
		fd = -1;
	}
}

bool CgiHandler::isDone() const
{
	return is_done_;
}
