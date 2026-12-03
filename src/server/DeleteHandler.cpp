/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   DeleteHandler.cpp                                  :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:22:24 by hermarti          #+#    #+#             */
/*   Updated: 2026/11/30 21:30:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/DeleteHandler.hpp"

#include <cerrno>
#include <string>
#include <unistd.h>

#include "config/FileConfig.hpp"
#include "config/LocationConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "server/StaticFileHandler.hpp"

static HttpResponse statusResponse(int code, const std::string& reason)
{
	HttpResponse response;

	response.setStatus(code, reason);
	return response;
}

DeleteHandler::DeleteHandler()
{
}

DeleteHandler::~DeleteHandler()
{
}

DeleteHandler::DeleteHandler(const DeleteHandler& other)
{
	(void) other;
}

DeleteHandler& DeleteHandler::operator=(const DeleteHandler& other)
{
	(void) other;
	return *this;
}

HttpResponse DeleteHandler::handle(HttpRequest& request, LocationConfig& config)
{
	const std::string PATH =
		StaticFileHandler::resolvePath(request.getUri(), config);
	if (PATH.empty())
	{
		return statusResponse(400, "Bad Request");
	}

	const int TYPE = FileConfig::getTypePath(PATH);
	if (TYPE == -1)
	{
		return statusResponse(404, "Not Found");
	}
	if (TYPE != 1)
	{
		return statusResponse(403, "Forbidden");
	}
	if (FileConfig::checkFileAccess(PATH, W_OK) != 0)
	{
		return statusResponse(403, "Forbidden");
	}

	errno = 0;
	if (unlink(PATH.c_str()) != 0)
	{
		if (errno == ENOENT)
		{
			return statusResponse(404, "Not Found");
		}
		if (errno == EACCES || errno == EPERM)
		{
			return statusResponse(403, "Forbidden");
		}
		return statusResponse(500, "Internal Server Error");
	}
	return statusResponse(204, "No Content");
}
