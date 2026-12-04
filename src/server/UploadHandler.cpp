/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   UploadHandler.cpp                                  :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:23:29 by hermarti          #+#    #+#             */
/*   Updated: 2026/11/30 21:30:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/UploadHandler.hpp"

#include <fstream>
#include <string>

#include "config/FileConfig.hpp"
#include "config/LocationConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "http/response/ResponseBuilder.hpp"

static const std::size_t MAX_FILENAME_LENGTH = 255;

static std::string pathWithoutQuery(const std::string& uri)
{
	const std::size_t QUERY = uri.find('?');
	if (QUERY == std::string::npos)
	{
		return uri;
	}
	return uri.substr(0, QUERY);
}

static std::string joinPath(const std::string& root, const std::string& name)
{
	if (root.empty())
	{
		return "";
	}
	std::string result = root;
	while (result.size() > 1 && result[result.size() - 1] == '/')
	{
		result.erase(result.size() - 1);
	}
	if (result == "/")
	{
		return result + name;
	}
	return result + '/' + name;
}

static HttpResponse statusResponse(int code, const std::string& reason)
{
	HttpResponse response;

	response.setStatus(code, reason);
	return response;
}

static std::string createdBody()
{
	return "<!DOCTYPE html>\n"
		   "<html lang=\"en\">\n"
		   "<head>\n"
		   "<meta charset=\"utf-8\">\n"
		   "<title>201 Created | webserv</title>\n"
		   "</head>\n"
		   "<body>\n"
		   "<h1>201 Created</h1>\n"
		   "<p>The upload was stored.</p>\n"
		   "</body>\n"
		   "</html>\n";
}

UploadHandler::UploadHandler()
{
}

UploadHandler::~UploadHandler()
{
}

UploadHandler::UploadHandler(const UploadHandler& other)
{
	(void) other;
}

UploadHandler& UploadHandler::operator=(const UploadHandler& other)
{
	(void) other;
	return *this;
}

std::string UploadHandler::extractFilename(const std::string& uri,
										   const LocationConfig& config)
{
	const std::string PATH = pathWithoutQuery(uri);

	if (config.path_.empty())
	{
		return "";
	}
	std::string base = config.path_;
	if (base.size() > 1 && base[base.size() - 1] == '/')
	{
		base.erase(base.size() - 1);
	}
	if (PATH.size() < base.size() || PATH.compare(0, base.size(), base) != 0)
	{
		return "";
	}
	if (PATH.size() > base.size() && base[base.size() - 1] != '/' &&
		PATH[base.size()] != '/')
	{
		return "";
	}
	std::string name = PATH.substr(base.size());
	if (!name.empty() && name[0] == '/')
	{
		name.erase(0, 1);
	}
	if (name.empty())
	{
		const std::size_t SLASH = base.rfind('/');
		name = base.substr(SLASH + 1);
	}
	return name;
}

bool UploadHandler::isSafeFilename(const std::string& name)
{
	if (name.empty() || name.size() > MAX_FILENAME_LENGTH || name == "." ||
		name == "..")
	{
		return false;
	}
	for (std::size_t i = 0; i < name.size(); ++i)
	{
		const unsigned char CHARACTER = static_cast<unsigned char>(name[i]);
		if (CHARACTER < 0x20 || CHARACTER == 0x7F || name[i] == '/' ||
			name[i] == '\\' || name[i] == '%')
		{
			return false;
		}
	}
	return true;
}

HttpResponse UploadHandler::handle(HttpRequest& request, LocationConfig& config)
{
	if (!config.upload_enabled_ || config.upload_store_.empty())
	{
		return statusResponse(403, "Forbidden");
	}

	const std::string NAME = extractFilename(request.getUri(), config);
	if (!isSafeFilename(NAME))
	{
		return statusResponse(400, "Bad Request");
	}
	if (FileConfig::getTypePath(config.upload_store_) != 2)
	{
		return statusResponse(500, "Internal Server Error");
	}
	if (FileConfig::checkFileAccess(config.upload_store_, W_OK | X_OK) != 0)
	{
		return statusResponse(403, "Forbidden");
	}

	const std::string TARGET = joinPath(config.upload_store_, NAME);
	if (FileConfig::getTypePath(TARGET) == 2)
	{
		return statusResponse(403, "Forbidden");
	}
	if (!storeFile(TARGET, request.getBody()))
	{
		return statusResponse(500, "Internal Server Error");
	}

	HttpResponse response =
		ResponseBuilder::buildHtmlResponse(201, createdBody());
	response.setHeader("Location", pathWithoutQuery(request.getUri()));
	return response;
}

bool UploadHandler::storeFile(const std::string& path, const std::string& body)
{
	std::ofstream file(path.c_str(),
					   std::ios::out | std::ios::binary | std::ios::trunc);
	if (!file.is_open())
	{
		return false;
	}
	file.write(body.c_str(), static_cast<std::streamsize>(body.size()));
	file.close();
	return !file.fail();
}
