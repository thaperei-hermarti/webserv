/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   StaticFileHandler.cpp                              :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:23:22 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:23:22 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/StaticFileHandler.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <dirent.h>
#include <sstream>
#include <vector>

#include "config/FileConfig.hpp"
#include "config/LocationConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "http/response/ResponseBuilder.hpp"

static std::string pathWithoutQuery(const std::string& uri)
{
	const std::size_t query = uri.find('?');
	if (query == std::string::npos)
	{
		return uri;
	}
	return uri.substr(0, query);
}

static bool hasParentSegment(const std::string& path)
{
	std::size_t start = 0;
	while (start <= path.size())
	{
		const std::size_t slash = path.find('/', start);
		const std::size_t end =
			slash == std::string::npos ? path.size() : slash;
		if (end - start == 2 && path.compare(start, 2, "..") == 0)
		{
			return true;
		}
		if (slash == std::string::npos)
		{
			break;
		}
		start = slash + 1;
	}
	return false;
}

static bool hasTrailingSlash(const std::string& path)
{
	return !path.empty() && path[path.size() - 1] == '/';
}

static std::string joinPath(const std::string& root, const std::string& suffix)
{
	if (root.empty())
	{
		return "";
	}
	if (suffix.empty())
	{
		return root;
	}
	std::string result = root;
	while (result.size() > 1 && result[result.size() - 1] == '/')
	{
		result.erase(result.size() - 1);
	}
	if (result == "/")
	{
		if (suffix[0] == '/')
		{
			result += suffix.substr(1);
		}
		else
		{
			result += suffix;
		}
		return result;
	}
	if (suffix[0] != '/')
	{
		result += '/';
	}
	result += suffix;
	return result;
}

static std::string escapeHtml(const std::string& value)
{
	std::string escaped;

	for (std::size_t i = 0; i < value.size(); ++i)
	{
		switch (value[i])
		{
			case '&':
				escaped += "&amp;";
				break;
			case '<':
				escaped += "&lt;";
				break;
			case '>':
				escaped += "&gt;";
				break;
			case '"':
				escaped += "&quot;";
				break;
			case '\'':
				escaped += "&#39;";
				break;
			default:
				escaped += value[i];
				break;
		}
	}
	return escaped;
}

static std::string encodePathSegment(const std::string& value)
{
	static const char HEX[] = "0123456789ABCDEF";
	std::string encoded;

	for (std::size_t i = 0; i < value.size(); ++i)
	{
		const unsigned char CHARACTER = static_cast<unsigned char>(value[i]);
		if (std::isalnum(CHARACTER) || CHARACTER == '-' || CHARACTER == '_' ||
			CHARACTER == '.' || CHARACTER == '~')
		{
			encoded += static_cast<char>(CHARACTER);
		}
		else
		{
			encoded += '%';
			encoded += HEX[CHARACTER >> 4];
			encoded += HEX[CHARACTER & 0x0F];
		}
	}
	return encoded;
}

static std::string redirectUriWithSlash(const std::string& uri)
{
	const std::size_t query = uri.find('?');
	if (query == std::string::npos)
	{
		return uri + "/";
	}
	return uri.substr(0, query) + "/" + uri.substr(query);
}

static std::string findIndexFile(const std::string& path,
								 const std::vector<std::string>& index_files)
{
	for (std::size_t i = 0; i < index_files.size(); ++i)
	{
		const std::string candidate = joinPath(path, index_files[i]);
		if (FileConfig::getTypePath(candidate) == 1 &&
			FileConfig::checkFileAccess(candidate, R_OK) == 0)
		{
			return candidate;
		}
	}
	return "";
}

static HttpResponse statusResponse(int code, const std::string& reason)
{
	HttpResponse response;

	response.setStatus(code, reason);
	return response;
}

std::string StaticFileHandler::resolvePath(const std::string& uri,
										   const LocationConfig& config)
{
	const std::string path = pathWithoutQuery(uri);
	if (path.empty() || config.path_.empty() || config.root_.empty())
	{
		return "";
	}
	std::string base = config.path_;
	if (base.size() > 1 && base[base.size() - 1] == '/')
	{
		base.erase(base.size() - 1);
	}
	if (path.size() < base.size() || path.compare(0, base.size(), base) != 0)
	{
		return "";
	}
	if (path.size() > base.size() && base[base.size() - 1] != '/' &&
		path[base.size()] != '/')
	{
		return "";
	}
	if (hasParentSegment(path))
	{
		return "";
	}
	return joinPath(config.root_, path.substr(base.size()));
}

StaticFileHandler::StaticFileHandler()
{
}

StaticFileHandler::~StaticFileHandler()
{
}

StaticFileHandler::StaticFileHandler(const StaticFileHandler& other)
{
	(void) other;
}

StaticFileHandler& StaticFileHandler::operator=(const StaticFileHandler& other)
{
	(void) other;
	return *this;
}

HttpResponse StaticFileHandler::handle(HttpRequest& request,
									   LocationConfig& config)
{
	const std::string uri = pathWithoutQuery(request.getUri());
	const std::string path = resolvePath(request.getUri(), config);
	if (path.empty())
	{
		return statusResponse(400, "Bad Request");
	}

	const int type = FileConfig::getTypePath(path);
	if (type == 1)
	{
		if (hasTrailingSlash(uri))
		{
			return statusResponse(404, "Not Found");
		}
		return serveFile(path);
	}
	if (type == 2)
	{
		if (!hasTrailingSlash(uri))
		{
			return ResponseBuilder::buildRedirect(
				redirectUriWithSlash(request.getUri()), 301);
		}
		const std::string index_path = findIndexFile(path, config.index_file_);
		if (!index_path.empty())
		{
			return serveFile(index_path);
		}
		if (config.autoindex_)
		{
			return listDirectory(path, uri);
		}
		return statusResponse(404, "Not Found");
	}
	if (type == -1)
	{
		return statusResponse(404, "Not Found");
	}
	return statusResponse(403, "Forbidden");
}

HttpResponse StaticFileHandler::serveFile(const std::string& path)
{
	if (FileConfig::checkFileAccess(path, R_OK) != 0)
	{
		return statusResponse(403, "Forbidden");
	}
	return ResponseBuilder::buildFromFile(path);
}

HttpResponse StaticFileHandler::listDirectory(const std::string& path,
											  const std::string& uri)
{
	DIR* directory = opendir(path.c_str());
	if (directory == NULL)
	{
		return statusResponse(403, "Forbidden");
	}

	std::vector<std::string> names;
	errno = 0;
	struct dirent* entry = readdir(directory);
	while (entry != NULL)
	{
		const std::string NAME(entry->d_name);
		if (NAME != "." && NAME != "..")
		{
			names.push_back(NAME);
		}
		errno = 0;
		entry = readdir(directory);
	}
	const int read_error = errno;
	closedir(directory);
	if (read_error != 0)
	{
		return statusResponse(500, "Internal Server Error");
	}

	std::sort(names.begin(), names.end());

	const std::string DISPLAY_PATH = uri.empty() ? "/" : uri;
	std::ostringstream body;
	body << "<!DOCTYPE html>\n"
		 << "<html lang=\"en\">\n"
		 << "<head>\n"
		 << "<meta charset=\"utf-8\">\n"
		 << "<meta name=\"viewport\" content=\"width=device-width, "
			"initial-scale=1\">\n"
		 << "<title>Index of " << escapeHtml(DISPLAY_PATH) << "</title>\n"
		 << "<style>\n"
		 << "*{box-sizing:border-box}\n"
		 << "body{margin:0 auto;max-width:760px;padding:48px 24px;"
			"background:#0b0d10;color:#f4f4f5;font-family:ui-monospace,"
			"SFMono-Regular,Menlo,Consolas,monospace;line-height:1.6}\n"
		 << "h1{font-size:clamp(24px,4vw,38px);letter-spacing:-.04em}\n"
		 << "a{color:#f4f4f5}\n"
		 << "li+li{margin-top:6px}\n"
		 << "footer{margin-top:24px;color:#8b949e;font-size:12px}\n"
		 << "</style>\n"
		 << "</head>\n"
		 << "<body>\n"
		 << "<h1>Index of " << escapeHtml(DISPLAY_PATH) << "</h1>\n"
		 << "<ul>\n";
	if (DISPLAY_PATH != "/")
	{
		body << "<li><a href=\"../\">../</a></li>\n";
	}
	for (std::size_t i = 0; i < names.size(); ++i)
	{
		const std::string FULL_PATH = joinPath(path, names[i]);
		const bool IS_DIRECTORY = FileConfig::getTypePath(FULL_PATH) == 2;
		body << "<li><a href=\"" << encodePathSegment(names[i])
			 << (IS_DIRECTORY ? "/" : "") << "\">" << escapeHtml(names[i])
			 << (IS_DIRECTORY ? "/" : "") << "</a></li>\n";
	}
	body << "</ul>\n"
		 << "<footer>webserv</footer>\n"
		 << "</body>\n"
		 << "</html>\n";
	return ResponseBuilder::buildHtmlResponse(200, body.str());
}
