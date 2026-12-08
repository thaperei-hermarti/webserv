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
	const std::size_t QUERY = uri.find('?');
	if (QUERY == std::string::npos)
	{
		return uri;
	}
	return uri.substr(0, QUERY);
}

static bool hasParentSegment(const std::string& path)
{
	std::size_t start = 0;
	while (start <= path.size())
	{
		const std::size_t SLASH = path.find('/', start);
		const std::size_t END =
			SLASH == std::string::npos ? path.size() : SLASH;
		if (END - start == 2 && path.compare(start, 2, "..") == 0)
		{
			return true;
		}
		if (SLASH == std::string::npos)
		{
			break;
		}
		start = SLASH + 1;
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
		if ((std::isalnum(CHARACTER) != 0) || CHARACTER == '-' ||
			CHARACTER == '_' || CHARACTER == '.' || CHARACTER == '~')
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
	const std::size_t QUERY = uri.find('?');
	if (QUERY == std::string::npos)
	{
		return uri + "/";
	}
	return uri.substr(0, QUERY) + "/" + uri.substr(QUERY);
}

static std::string findIndexFile(const std::string& path,
								 const std::vector<std::string>& index_files)
{
	for (std::size_t i = 0; i < index_files.size(); ++i)
	{
		const std::string CANDIDATE = joinPath(path, index_files[i]);
		if (FileConfig::getTypePath(CANDIDATE) == 1 &&
			FileConfig::checkFileAccess(CANDIDATE, R_OK) == 0)
		{
			return CANDIDATE;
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
	const std::string PATH = pathWithoutQuery(uri);
	if (PATH.empty() || config.path_.empty() || config.root_.empty() ||
		PATH.compare(0, config.path_.size(), config.path_) != 0)
	{
		return "";
	}
	const std::string SUFFIX = PATH.substr(config.path_.size());
	if (!SUFFIX.empty() && SUFFIX[0] != '/' &&
		config.path_[config.path_.size() - 1] != '/')
	{
		return "";
	}
	if (hasParentSegment(PATH))
	{
		return "";
	}
	return joinPath(config.root_, SUFFIX);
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
	const std::string URI = pathWithoutQuery(request.getUri());
	const std::string PATH = resolvePath(request.getUri(), config);
	if (PATH.empty())
	{
		return statusResponse(400, "Bad Request");
	}

	const int TYPE = FileConfig::getTypePath(PATH);
	if (TYPE == 1)
	{
		if (hasTrailingSlash(URI))
		{
			return statusResponse(404, "Not Found");
		}
		return serveFile(PATH);
	}
	if (TYPE == 2)
	{
		if (!hasTrailingSlash(URI))
		{
			return ResponseBuilder::buildRedirect(
				redirectUriWithSlash(request.getUri()), 301);
		}
		const std::string INDEX_PATH = findIndexFile(PATH, config.index_file_);
		if (!INDEX_PATH.empty())
		{
			return serveFile(INDEX_PATH);
		}
		if (config.autoindex_)
		{
			return listDirectory(PATH, URI);
		}
		return statusResponse(403, "Forbidden");
	}
	if (TYPE == -1)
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
	const int READ_ERROR = errno;
	closedir(directory);
	if (READ_ERROR != 0)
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
