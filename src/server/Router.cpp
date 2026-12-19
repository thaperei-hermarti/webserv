/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Router.cpp                                         :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:22:52 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:22:52 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/Router.hpp"

#include <algorithm>
#include <sstream>

#include "cgi/CgiHandler.hpp"
#include "config/ServerConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "http/response/ResponseBuilder.hpp"
#include "server/DeleteHandler.hpp"
#include "server/StaticFileHandler.hpp"
#include "server/UploadHandler.hpp"

static bool isKnownMethod(const std::string& method)
{
	return method == "GET" || method == "HEAD" || method == "POST" ||
		   method == "DELETE";
}

static bool isMethodAllowed(const std::vector<std::string>& allowed,
							const std::string& method)
{
	return std::find(allowed.begin(), allowed.end(), method) != allowed.end();
}

static std::string allowedMethodList(const std::vector<std::string>& allowed)
{
	std::ostringstream methods;

	for (std::size_t i = 0; i < allowed.size(); ++i)
	{
		if (i != 0)
		{
			methods << ", ";
		}
		methods << allowed[i];
	}
	return methods.str();
}

static bool
parseRedirect(const std::string& redirect, int& code, std::string& target)
{
	std::istringstream input(redirect);

	return static_cast<bool>(input >> code >> target);
}

static HttpResponse statusResponse(int code, const std::string& reason)
{
	HttpResponse response;

	response.setStatus(code, reason);
	return response;
}

Router::Router()
{
}

Router::~Router()
{
}

Router::Router(const Router& other)
{
	(void) other;
}

Router& Router::operator=(const Router& other)
{
	(void) other;
	return *this;
}

HttpResponse Router::route(HttpRequest& request, ServerConfig& config)
{
	if (!isKnownMethod(request.getMethod()))
	{
		return ResponseBuilder::buildErrorResponse(501, config);
	}
	LocationConfig* location = config.matchLocation(request.getUri());
	if (location == NULL)
	{
		return ResponseBuilder::buildErrorResponse(404, config);
	}
	const std::size_t BODY_LIMIT = location->client_max_body_size_set_
									   ? location->client_max_body_size_
									   : config.getClientMaxBodySize();
	if (request.getBody().size() > BODY_LIMIT)
	{
		return ResponseBuilder::buildErrorResponse(413, config);
	}

	HttpResponse response = dispatchToHandler(*location, request);
	if (response.getStatusCode() < 400)
	{
		return response;
	}

	const int STATUS = response.getStatusCode();
	response = ResponseBuilder::buildErrorResponse(STATUS, config);
	if (STATUS == 405)
	{
		response.setHeader("Allow",
						   allowedMethodList(location->allowed_methods_));
	}
	return response;
}

bool Router::isCgiRequest(HttpRequest& request, ServerConfig& config)
{
	LocationConfig* location = config.matchLocation(request.getUri());
	if (location == NULL ||
		!isMethodAllowed(location->allowed_methods_, request.getMethod()) ||
		!location->redirect_.empty())
	{
		return false;
	}
	return CgiHandler::matchesRequest(request, *location);
}

HttpResponse Router::dispatchToHandler(LocationConfig& config,
									   HttpRequest& request)
{
	if (!isMethodAllowed(config.allowed_methods_, request.getMethod()))
	{
		return statusResponse(405, "Method Not Allowed");
	}
	if (!config.redirect_.empty())
	{
		int code = 0;
		std::string target;
		if (!parseRedirect(config.redirect_, code, target))
		{
			return statusResponse(500, "Internal Server Error");
		}
		return ResponseBuilder::buildRedirect(target, code);
	}
	if (request.getMethod() == "GET")
	{
		StaticFileHandler handler;
		return handler.handle(request, config);
	}
	if (request.getMethod() == "POST")
	{
		UploadHandler handler;
		return handler.handle(request, config);
	}
	if (request.getMethod() == "DELETE")
	{
		DeleteHandler handler;
		return handler.handle(request, config);
	}
	return statusResponse(405, "Method Not Allowed");
}
