/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   CgiHandler.cpp                                     :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:20:30 by hermarti          #+#    #+#             */
/*   Updated: 2026/12/04 23:33:35 by thaperei          ###   ########.fr      */
/*                                                                            */
/* ************************************************************************** */

#include "cgi/CgiHandler.hpp"
#include "cgi/ICgiResponseSink.hpp"

#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

#include "logger/Logger.hpp"
#include "cgi/CgiPipeEventHandler.hpp"
#include "server/EventType.hpp"
#include "server/Reactor.hpp"
#include "server/StaticFileHandler.hpp"

namespace
{
const time_t CGI_TIMEOUT_SECONDS = 30;
const time_t CGI_MAX_SECONDS = 60;
const std::size_t CGI_MAX_OUTPUT_BYTES = 128 * 1024 * 1024;

std::string absolutePath(const std::string& path)
{
	if (path.empty() || path[0] == '/')
	{
		return path;
	}
	char buffer[4096];
	if (getcwd(buffer, sizeof(buffer)) == NULL)
	{
		return path;
	}
	std::string result(buffer);
	if (result.empty() || result[result.size() - 1] != '/')
	{
		result += '/';
	}
	return result + path;
}

std::string uriPath(const std::string& uri)
{
	const std::size_t QUERY = uri.find('?');
	return QUERY == std::string::npos ? uri : uri.substr(0, QUERY);
}

std::string lowerCopy(const std::string& value)
{
	std::string lower(value);
	for (std::size_t i = 0; i < lower.size(); ++i)
	{
		lower[i] = static_cast<char>(
			std::tolower(static_cast<unsigned char>(lower[i])));
	}
	return lower;
}

std::string trimValue(const std::string& value)
{
	const std::size_t FIRST = value.find_first_not_of(" \t");
	if (FIRST == std::string::npos)
	{
		return "";
	}
	const std::size_t LAST = value.find_last_not_of(" \t");
	return value.substr(FIRST, LAST - FIRST + 1);
}

bool validPort(const std::string& port)
{
	if (port.empty())
	{
		return false;
	}
	unsigned int value = 0;
	for (std::size_t i = 0; i < port.size(); ++i)
	{
		if (std::isdigit(static_cast<unsigned char>(port[i])) == 0)
		{
			return false;
		}
		value = value * 10 + static_cast<unsigned int>(port[i] - '0');
		if (value > 65535)
		{
			return false;
		}
	}
	return value > 0;
}

bool findScript(const std::string& uri,
				const LocationConfig& config,
				std::string& script_uri,
				std::string& path_info,
				std::string& interpreter)
{
	const std::string PATH = uriPath(uri);
	std::size_t best_boundary = std::string::npos;
	std::string best_extension;
	for (std::map<std::string, std::string>::const_iterator it =
			 config.cgi_extensions_.begin();
		 it != config.cgi_extensions_.end();
		 ++it)
	{
		std::size_t pos = PATH.find(it->first);
		while (pos != std::string::npos)
		{
			const std::size_t END = pos + it->first.size();
			if ((END == PATH.size() || PATH[END] == '/') &&
				(best_boundary == std::string::npos || END < best_boundary))
			{
				best_boundary = END;
				best_extension = it->first;
			}
			pos = PATH.find(it->first, pos + 1);
		}
	}
	if (best_boundary == std::string::npos)
	{
		return false;
	}
	script_uri = PATH.substr(0, best_boundary);
	path_info = PATH.substr(best_boundary);
	interpreter = config.cgi_extensions_.find(best_extension)->second;
	return true;
}

void parseHost(const std::string& authority,
			   int listener_port,
			   const std::string& fallback_name,
			   std::string& server_name,
			   std::string& server_port)
{
	server_name.clear();
	server_port.clear();
	if (!authority.empty() && authority[0] == '[')
	{
		const std::size_t CLOSE = authority.find(']');
		if (CLOSE != std::string::npos)
		{
			server_name = authority.substr(1, CLOSE - 1);
			if (CLOSE + 1 < authority.size() && authority[CLOSE + 1] == ':')
			{
				server_port = authority.substr(CLOSE + 2);
			}
		}
	}
	else
	{
		const std::size_t COLON = authority.rfind(':');
		if (COLON != std::string::npos && authority.find(':') == COLON)
		{
			server_name = authority.substr(0, COLON);
			server_port = authority.substr(COLON + 1);
		}
		else
		{
			server_name = authority;
		}
	}
	if (server_name.empty())
	{
		server_name = fallback_name;
	}
	if (!validPort(server_port))
	{
		std::ostringstream port;
		port << listener_port;
		server_port = port.str();
	}
}
} // namespace

CgiHandler::CgiHandler()
	: pid_(-1), input_offset_(0), start_time_(0), next_check_time_(0),
	  last_progress_(0), child_status_(0), child_exited_(false),
	  stdout_eof_(false), is_done_(false), timed_out_(false),
	  gateway_error_(false), reactor_(NULL), sink_(NULL), input_handler_(NULL),
	  output_handler_(NULL)
{
	stdin_pipe_[0] = stdin_pipe_[1] = -1;
	stdout_pipe_[0] = stdout_pipe_[1] = -1;
}

CgiHandler::CgiHandler(Reactor* reactor, ICgiResponseSink* sink)
	: pid_(-1), input_offset_(0), start_time_(0), next_check_time_(0),
	  last_progress_(0), child_status_(0), child_exited_(false),
	  stdout_eof_(false), is_done_(false), timed_out_(false),
	  gateway_error_(false), reactor_(reactor), sink_(sink),
	  input_handler_(NULL), output_handler_(NULL)
{
	stdin_pipe_[0] = stdin_pipe_[1] = -1;
	stdout_pipe_[0] = stdout_pipe_[1] = -1;
}

CgiHandler::~CgiHandler()
{
	closeInput();
	closeOutput();
	if (pid_ > 0)
	{
		kill(pid_, SIGKILL);
		while (waitpid(pid_, NULL, 0) < 0 && errno == EINTR)
		{
		}
	}
}

bool CgiHandler::matchesRequest(const HttpRequest& request,
								const LocationConfig& config)
{
	std::string script_uri;
	std::string path_info;
	std::string interpreter;
	return findScript(
		request.getUri(), config, script_uri, path_info, interpreter);
}

bool CgiHandler::parseOutput(const std::string& output, HttpResponse& response)
{
	const std::size_t HEADERS_END = output.find("\r\n\r\n");
	if (HEADERS_END == std::string::npos)
	{
		return false;
	}
	const std::string HEADERS = output.substr(0, HEADERS_END);
	const std::string BODY = output.substr(HEADERS_END + 4);
	int status = 200;
	std::string reason = "OK";
	std::size_t start = 0;
	while (start <= HEADERS.size())
	{
		const std::size_t END = HEADERS.find("\r\n", start);
		const std::string LINE = HEADERS.substr(
			start, END == std::string::npos ? std::string::npos : END - start);
		if (!LINE.empty())
		{
			const std::size_t COLON = LINE.find(':');
			if (COLON == std::string::npos)
			{
				return false;
			}
			const std::string NAME = trimValue(LINE.substr(0, COLON));
			const std::string VALUE = trimValue(LINE.substr(COLON + 1));
			if (NAME.empty())
			{
				return false;
			}
			const std::string LOWER = lowerCopy(NAME);
			if (LOWER == "status")
			{
				std::istringstream input(VALUE);
				if (!(input >> status) || status < 100 || status > 599)
				{
					return false;
				}
				std::string text;
				std::getline(input, text);
				reason = trimValue(text);
			}
			else if (LOWER != "content-length")
			{
				response.setHeader(NAME, VALUE);
			}
		}
		if (END == std::string::npos)
		{
			break;
		}
		start = END + 2;
	}
	response.setStatus(status, reason);
	response.setBody(BODY);
	return true;
}

bool CgiHandler::start(HttpRequest& request,
					   LocationConfig& config,
					   const std::string& host,
					   int listener_port)
{
	if (reactor_ == NULL || sink_ == NULL || pid_ >= 0 || is_done_)
	{
		fail(502, "Bad Gateway");
		return false;
	}
	input_buffer_ = request.getBody();
	input_offset_ = 0;
	output_buffer_.clear();
	last_progress_ = time(NULL);
	response_ = HttpResponse();
	gateway_error_ = false;
	return execute(request, config, host, listener_port);
}

bool CgiHandler::execute(HttpRequest& request,
						 LocationConfig& config,
						 const std::string& host,
						 int listener_port)
{
	std::string script_uri;
	std::string path_info;
	std::string interpreter;
	if (!findScript(
			request.getUri(), config, script_uri, path_info, interpreter))
	{
		fail(502, "Bad Gateway");
		return false;
	}
	const std::string SCRIPT =
		absolutePath(StaticFileHandler::resolvePath(script_uri, config));
	const std::string EXECUTABLE = absolutePath(interpreter);
	if (SCRIPT.empty())
	{
		fail(502, "Bad Gateway");
		return false;
	}

	if (pipe(stdin_pipe_) < 0)
	{
		Logger::error("Creating CGI stdin pipe");
		fail(502, "Bad Gateway");
		return false;
	}
	if (pipe(stdout_pipe_) < 0)
	{
		Logger::error("Creating CGI stdout pipe");
		closeFd(stdin_pipe_[0]);
		closeFd(stdin_pipe_[1]);
		fail(502, "Bad Gateway");
		return false;
	}
	buildEnv(request, config, host, listener_port);
	pid_ = fork();
	if (pid_ < 0)
	{
		Logger::error("Forking CGI process");
		closeInput();
		closeOutput();
		fail(502, "Bad Gateway");
		return false;
	}
	if (pid_ == 0)
	{
		if (dup2(stdin_pipe_[0], STDIN_FILENO) < 0 ||
			dup2(stdout_pipe_[1], STDOUT_FILENO) < 0)
		{
			_exit(127);
		}
		close(stdin_pipe_[0]);
		close(stdin_pipe_[1]);
		close(stdout_pipe_[0]);
		close(stdout_pipe_[1]);

		const std::size_t SLASH = SCRIPT.rfind('/');
		const std::string SCRIPT_DIR = SLASH == std::string::npos || SLASH == 0
										   ? "/"
										   : SCRIPT.substr(0, SLASH);
		const std::string SCRIPT_NAME =
			SLASH == std::string::npos ? SCRIPT : SCRIPT.substr(SLASH + 1);
		if (chdir(SCRIPT_DIR.c_str()) != 0)
		{
			_exit(126);
		}
		std::vector<char*> envp = toCharArray();
		char* argv[3];
		argv[0] = const_cast<char*>(EXECUTABLE.c_str());
		argv[1] = const_cast<char*>(SCRIPT_NAME.c_str());
		argv[2] = NULL;
		execve(argv[0], argv, &envp[0]);
		_exit(127);
	}

	closeFd(stdin_pipe_[0]);
	closeFd(stdout_pipe_[1]);
	start_time_ = time(NULL);
	next_check_time_ = start_time_ + 1;
	int flags = fcntl(stdout_pipe_[0], F_GETFL, 0);
	if (flags < 0 || fcntl(stdout_pipe_[0], F_SETFL, flags | O_NONBLOCK) < 0)
	{
		Logger::error("Configuring CGI stdout pipe");
		kill(pid_, SIGKILL);
		while (waitpid(pid_, NULL, 0) < 0 && errno == EINTR)
		{
		}
		pid_ = -1;
		closeOutput();
		closeInput();
		fail(502, "Bad Gateway");
		return false;
	}
	output_handler_ = new CgiPipeEventHandler(*this, stdout_pipe_[0], false);
	reactor_->registerOwnedHandler(output_handler_, READ);
	if (!reactor_->isRegistered(stdout_pipe_[0]))
	{
		output_handler_ = NULL;
		kill(pid_, SIGKILL);
		while (waitpid(pid_, NULL, 0) < 0 && errno == EINTR)
		{
		}
		pid_ = -1;
		closeInput();
		closeOutput();
		fail(502, "Bad Gateway");
		return false;
	}

	if (input_buffer_.empty())
	{
		closeInput();
	}
	else
	{
		flags = fcntl(stdin_pipe_[1], F_GETFL, 0);
		if (flags < 0 || fcntl(stdin_pipe_[1], F_SETFL, flags | O_NONBLOCK) < 0)
		{
			Logger::error("Configuring CGI stdin pipe");
			kill(pid_, SIGKILL);
			while (waitpid(pid_, NULL, 0) < 0 && errno == EINTR)
			{
			}
			pid_ = -1;
			closeInput();
			closeOutput();
			fail(502, "Bad Gateway");
			return false;
		}
		input_handler_ = new CgiPipeEventHandler(*this, stdin_pipe_[1], true);
		reactor_->registerOwnedHandler(input_handler_, WRITE);
		if (!reactor_->isRegistered(stdin_pipe_[1]))
		{
			input_handler_ = NULL;
			kill(pid_, SIGKILL);
			while (waitpid(pid_, NULL, 0) < 0 && errno == EINTR)
			{
			}
			pid_ = -1;
			closeInput();
			closeOutput();
			fail(502, "Bad Gateway");
			return false;
		}
	}
	return true;
}

void CgiHandler::readChildOutput()
{
	char buffer[65536];
	const ssize_t BYTES_READ = read(stdout_pipe_[0], buffer, sizeof(buffer));
	if (BYTES_READ > 0)
	{
		output_buffer_.append(buffer, static_cast<std::size_t>(BYTES_READ));
		last_progress_ = time(NULL);
		if (output_buffer_.size() > CGI_MAX_OUTPUT_BYTES)
		{
			gateway_error_ = true;
			stopChild();
			closeInput();
			closeOutput();
			stdout_eof_ = true;
			finish();
		}
		return;
	}
	if (BYTES_READ < 0)
	{
		gateway_error_ = true;
	}
	stdout_eof_ = true;
	closeOutput();
	checkChild();
	next_check_time_ = time(NULL) + 1;
	if (child_exited_)
	{
		finish();
	}
}

void CgiHandler::writeChildInput()
{
	if (input_offset_ >= input_buffer_.size())
	{
		closeInput();
		return;
	}
	const ssize_t BYTES_WRITTEN = write(stdin_pipe_[1],
										input_buffer_.data() + input_offset_,
										input_buffer_.size() - input_offset_);
	if (BYTES_WRITTEN <= 0)
	{
		closeInput();
		return;
	}
	last_progress_ = time(NULL);
	input_offset_ += static_cast<std::size_t>(BYTES_WRITTEN);
	if (input_offset_ == input_buffer_.size())
	{
		input_buffer_.clear();
		input_offset_ = 0;
		closeInput();
		return;
	}
	if (input_offset_ > 4 * 1024 * 1024)
	{
		input_buffer_.erase(0, input_offset_);
		input_offset_ = 0;
	}
}

bool CgiHandler::isTimedOut(time_t now) const
{
	return !is_done_ && (now >= next_check_time_ ||
						 now - last_progress_ >= CGI_TIMEOUT_SECONDS ||
						 now - start_time_ >= CGI_MAX_SECONDS);
}

void CgiHandler::handleTimeout()
{
	if (is_done_)
	{
		return;
	}
	const time_t NOW = time(NULL);
	next_check_time_ = NOW + 1;
	checkChild();
	if (NOW - last_progress_ >= CGI_TIMEOUT_SECONDS ||
		NOW - start_time_ >= CGI_MAX_SECONDS)
	{
		timed_out_ = true;
		stopChild();
		closeInput();
		closeOutput();
		stdout_eof_ = true;
	}
	if (stdout_eof_ && child_exited_)
	{
		finish();
	}
}

void CgiHandler::checkChild()
{
	if (pid_ <= 0 || child_exited_)
	{
		return;
	}
	pid_t result;
	do
	{
		result = waitpid(pid_, &child_status_, WNOHANG);
	} while (result < 0 && errno == EINTR);
	if (result == pid_)
	{
		child_exited_ = true;
		pid_ = -1;
	}
	else if (result < 0)
	{
		gateway_error_ = true;
		if (errno == ECHILD)
		{
			child_exited_ = true;
			pid_ = -1;
		}
	}
}

void CgiHandler::stopChild()
{
	if (pid_ > 0)
	{
		kill(pid_, SIGKILL);
		while (waitpid(pid_, &child_status_, 0) < 0 && errno == EINTR)
		{
		}
		child_exited_ = true;
		pid_ = -1;
	}
}

void CgiHandler::finish()
{
	if (is_done_)
	{
		return;
	}
	is_done_ = true;
	if (timed_out_)
	{
		response_.setStatus(504, "Gateway Timeout");
		gateway_error_ = true;
	}
	else if (gateway_error_ || !WIFEXITED(child_status_) ||
			 WEXITSTATUS(child_status_) != 0 || output_buffer_.empty())
	{
		response_.setStatus(502, "Bad Gateway");
		gateway_error_ = true;
	}
	if (sink_ != NULL)
	{
		sink_->onCgiComplete(this, output_buffer_, gateway_error_);
	}
	std::string().swap(output_buffer_);
}

void CgiHandler::fail(int status, const std::string& reason)
{
	response_.setStatus(status, reason);
	gateway_error_ = true;
	is_done_ = true;
}

void CgiHandler::closeInput()
{
	if (stdin_pipe_[1] >= 0 && reactor_ != NULL)
	{
		reactor_->unregisterHandler(stdin_pipe_[1]);
	}
	input_handler_ = NULL;
	closeFd(stdin_pipe_[0]);
	closeFd(stdin_pipe_[1]);
}

void CgiHandler::closeOutput()
{
	if (stdout_pipe_[0] >= 0 && reactor_ != NULL)
	{
		reactor_->unregisterHandler(stdout_pipe_[0]);
	}
	output_handler_ = NULL;
	closeFd(stdout_pipe_[0]);
	closeFd(stdout_pipe_[1]);
}

void CgiHandler::buildEnv(HttpRequest& request,
						  LocationConfig& config,
						  const std::string& host,
						  int listener_port)
{
	env_.clear();
	std::string script_uri;
	std::string path_info;
	std::string interpreter;
	findScript(request.getUri(), config, script_uri, path_info, interpreter);

	const std::string& uri = request.getUri();
	const std::size_t QUESTION_MARK = uri.find('?');
	const std::string SCRIPT_FILENAME =
		absolutePath(StaticFileHandler::resolvePath(script_uri, config));
	const std::string QUERY_STRING =
		QUESTION_MARK == std::string::npos ? "" : uri.substr(QUESTION_MARK + 1);
	std::string server_name;
	std::string server_port;
	parseHost(host, listener_port, "localhost", server_name, server_port);
	env_.push_back("REQUEST_METHOD=" + request.getMethod());
	env_.push_back("QUERY_STRING=" + QUERY_STRING);
	env_.push_back("SERVER_PROTOCOL=" + request.getVersion());
	env_.push_back("SERVER_SOFTWARE=webserv/1.0");
	env_.push_back("GATEWAY_INTERFACE=CGI/1.1");
	env_.push_back("PATH_INFO=" + uriPath(uri));
	env_.push_back("PATH_TRANSLATED=" + SCRIPT_FILENAME);
	env_.push_back("SCRIPT_NAME=");
	env_.push_back("SCRIPT_FILENAME=" + SCRIPT_FILENAME);
	env_.push_back("SERVER_NAME=" + server_name);
	env_.push_back("SERVER_PORT=" + server_port);

	if (!request.getHeader("content-type").empty())
	{
		env_.push_back("CONTENT_TYPE=" + request.getHeader("content-type"));
	}
	std::ostringstream length_stream;
	length_stream << request.getBody().size();
	env_.push_back("CONTENT_LENGTH=" + length_stream.str());

	for (std::map<std::string, std::string>::const_iterator it =
			 request.getHeaders().begin();
		 it != request.getHeaders().end();
		 ++it)
	{
		if (it->first == "content-type" || it->first == "content-length")
		{
			continue;
		}
		env_.push_back("HTTP_" + toUpperWithUnderscores(it->first) + "=" +
					   it->second);
	}
}

std::vector<char*> CgiHandler::toCharArray()
{
	std::vector<char*> result;
	result.reserve(env_.size() + 1);
	for (std::size_t i = 0; i < env_.size(); ++i)
	{
		result.push_back(const_cast<char*>(env_[i].c_str()));
	}
	result.push_back(NULL);
	return result;
}

const HttpResponse& CgiHandler::getResponse() const
{
	return response_;
}

std::string CgiHandler::toUpperWithUnderscores(const std::string& str)
{
	std::string normalized_str(str);
	for (std::size_t i = 0; i < normalized_str.size(); ++i)
	{
		if (normalized_str[i] == '-')
		{
			normalized_str[i] = '_';
		}
		else
		{
			normalized_str[i] = static_cast<char>(
				std::toupper(static_cast<unsigned char>(normalized_str[i])));
		}
	}
	return normalized_str;
}

void CgiHandler::closeFd(int& fd)
{
	if (fd >= 0)
	{
		close(fd);
		fd = -1;
	}
}
