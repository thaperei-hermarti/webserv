/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   main.cpp                                           :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/07/31 17:53:46 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:26:31 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "WebServ.hpp"
#include "http/response/HttpResponse.hpp"
#include "cgi/CgiHandler.hpp"
#include "http/request/HttpRequest.hpp"
#include <string>
#include <iostream>
#include <ostream>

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

int main(int argc, char* argv[])
{
	if (argc > 2)
	{
		return (1);
	}
	(void) argv;
	try
	{
		HttpRequest request;
		LocationConfig config;
		config.root_ = "/var/www/cgi-bin";
		std::map<std::string, std::string> headers;
		headers["host"] = "example.test:8080";
		headers["x-request-id"] = "abc-123";
		setRequest(request, "GET", "/test/cgi.py/foo/bar?q=value", "", headers);

		CgiHandler handler;
		handler.buildEnv(request, config);
		std::vector<std::string> environment = asStrings(handler.toCharArray());
		for (std::vector<std::string>::iterator it = environment.begin();
			 it != environment.end();
			 ++it)
		{
			std::cout << *it << std::endl;
		}
	}
	catch (std::runtime_error& e)
	{
		std::cerr << e.what() << "\n";
		return (1);
	}
	return 0;
}
