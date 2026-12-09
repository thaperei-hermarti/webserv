/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   cgi_handler_test.cpp                               :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:23:57 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:23:57 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "http/request/HttpRequest.hpp"
#include "config/LocationConfig.hpp"
#include "server/IEventHandler.hpp"
#include "server/IRequestHandler.hpp"

#define private public
#include "cgi/CgiHandler.hpp"
#undef private

#include <algorithm>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <vector>

namespace
{
void setRequest(HttpRequest& request,
				const std::string& method,
				const std::string& uri,
				const std::string& body,
				const std::map<std::string, std::string>& headers)
{
	const_cast<std::string&>(request.getMethod()) = method;
	const_cast<std::string&>(request.getUri()) = uri;
	const_cast<std::string&>(request.getBody()) = body;
	const_cast<std::map<std::string, std::string>&>(request.getHeaders()) =
		headers;
}

std::vector<std::string> asStrings(const std::vector<char*>& environment)
{
	std::vector<std::string> result;
	for (std::size_t i = 0; environment[i] != NULL; ++i)
	{
		result.push_back(environment[i]);
	}
	return result;
}
} // namespace

TEST(CgiHandlerTest, BuildsGetEnvironment)
{
	HttpRequest request;
	LocationConfig config;
	config.path_ = "/";
	config.root_ = "/var/www/cgi-bin";
	config.cgi_extensions_[".py"] = "/usr/bin/python3";
	std::map<std::string, std::string> headers;
	headers["host"] = "example.test:8080";
	headers["x-request-id"] = "abc-123";
	setRequest(request, "GET", "/hello.py?name=webserv", "", headers);

	CgiHandler handler;
	handler.buildEnv(request, config, "example.test", 8080);
	std::vector<std::string> environment = asStrings(handler.toCharArray());

	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "REQUEST_METHOD=GET"),
		environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"SCRIPT_NAME=/hello.py"),
			  environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"SCRIPT_FILENAME=/var/www/cgi-bin/hello.py"),
			  environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"QUERY_STRING=name=webserv"),
			  environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"SERVER_NAME=example.test"),
			  environment.end());
	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "SERVER_PORT=8080"),
		environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"HTTP_X_REQUEST_ID=abc-123"),
			  environment.end());
}

TEST(CgiHandlerTest, BuildsPostEnvironmentAndNullTerminatesArray)
{
	HttpRequest request;
	LocationConfig config;
	config.root_ = "/srv/cgi";
	config.cgi_extensions_[".py"] = "/usr/bin/python3";
	std::map<std::string, std::string> headers;
	headers["content-type"] = "application/x-www-form-urlencoded";
	headers["content-length"] = "12";
	setRequest(request, "POST", "/submit.py", "name=webserv", headers);

	CgiHandler handler;
	handler.buildEnv(request, config, "localhost", 80);
	std::vector<char*> environment = handler.toCharArray();
	std::vector<std::string> values = asStrings(environment);

	EXPECT_NE(std::find(values.begin(),
						values.end(),
						"CONTENT_TYPE=application/x-www-form-urlencoded"),
			  values.end());
	EXPECT_NE(std::find(values.begin(), values.end(), "CONTENT_LENGTH=12"),
			  values.end());
	EXPECT_EQ(environment[values.size()], static_cast<char*>(NULL));
}

TEST(CgiHandlerTest, BuildsScriptPathInfoAndUsesListenerPortFallback)
{
	HttpRequest request;
	LocationConfig config;
	config.path_ = "/cgi";
	config.root_ = "/srv/cgi";
	config.cgi_extensions_[".py"] = "/usr/bin/python3";
	std::map<std::string, std::string> headers;
	headers["host"] = "example.test";
	setRequest(request, "GET", "/cgi/hello.py/docs?x=1", "", headers);

	CgiHandler handler;
	handler.buildEnv(request, config, "example.test", 8080);
	const std::vector<std::string> environment =
		asStrings(handler.toCharArray());

	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"SCRIPT_NAME=/cgi/hello.py"),
			  environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"SCRIPT_FILENAME=/srv/cgi/hello.py"),
			  environment.end());
	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "PATH_INFO=/docs"),
		environment.end());
	EXPECT_NE(std::find(environment.begin(),
						environment.end(),
						"PATH_TRANSLATED=/srv/cgi/docs"),
			  environment.end());
	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "QUERY_STRING=x=1"),
		environment.end());
	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "SERVER_PORT=8080"),
		environment.end());
}

TEST(CgiHandlerTest, ParsesBracketedIpv6HostAuthority)
{
	HttpRequest request;
	LocationConfig config;
	config.cgi_extensions_[".py"] = "/usr/bin/python3";
	std::map<std::string, std::string> headers;
	headers["host"] = "[::1]:9000";
	setRequest(request, "GET", "/hello.py", "", headers);

	CgiHandler handler;
	handler.buildEnv(request, config, "[::1]:9000", 8080);
	const std::vector<std::string> environment =
		asStrings(handler.toCharArray());

	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "SERVER_NAME=::1"),
		environment.end());
	EXPECT_NE(
		std::find(environment.begin(), environment.end(), "SERVER_PORT=9000"),
		environment.end());
}

TEST(CgiHandlerTest, TimesOutWithGatewayTimeout)
{
	CgiHandler handler;
	handler.start_time_ = time(NULL) - TIMEOUT_CGI;
	handler.child_exited_ = true;
	handler.stdout_eof_ = true;

	ASSERT_TRUE(handler.isTimedOut(time(NULL)));
	handler.handleTimeout();

	EXPECT_EQ(504, handler.getResponse().getStatusCode());
}
