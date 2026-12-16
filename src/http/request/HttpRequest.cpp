/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   HttpRequest.cpp                                    :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:21:03 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:21:04 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "http/request/HttpRequest.hpp"
#include <cctype>

// helper to case-insensitivity

static std::string toLower(const std::string& str)
{
	std::string lower = str;
	for (std::size_t i = 0; i < lower.size(); ++i)
	{
		lower[i] = static_cast<char>(
			std::tolower(static_cast<unsigned char>(lower[i])));
	}
	return lower;
}

HttpRequest::HttpRequest() : is_chunked_(false)
{
}

HttpRequest::~HttpRequest()
{
}

HttpRequest::HttpRequest(const HttpRequest& other)
	: method_(other.method_), uri_(other.uri_), version_(other.version_),
	  headers_(other.headers_), body_(other.body_),
	  is_chunked_(other.is_chunked_)
{
}

HttpRequest& HttpRequest::operator=(const HttpRequest& other)
{
	if (this != &other)
	{
		method_ = other.method_;
		uri_ = other.uri_;
		version_ = other.version_;
		headers_ = other.headers_;
		body_ = other.body_;
		is_chunked_ = other.is_chunked_;
	}
	return *this;
}

const std::string& HttpRequest::getMethod() const
{
	return method_;
}

const std::string& HttpRequest::getUri() const
{
	return uri_;
}

const std::string& HttpRequest::getVersion() const
{
	return version_;
}

const std::string& HttpRequest::getHeader(const std::string& name) const
{
	static const std::string EMPTY;
	std::map<std::string, std::string>::const_iterator it =
		headers_.find(toLower(name));
	return it != headers_.end() ? it->second : EMPTY;
}

const std::string& HttpRequest::getBody() const
{
	return body_;
}

bool HttpRequest::isChunked() const
{
	return is_chunked_;
}

const std::map<std::string, std::string>& HttpRequest::getHeaders() const
{
	return headers_;
}

void HttpRequest::setMethod(const std::string& method)
{
	method_ = method;
}

void HttpRequest::setUri(const std::string& uri)
{
	uri_ = uri;
}

void HttpRequest::setVersion(const std::string& version)
{
	version_ = version;
}

void HttpRequest::appendBody(const char* data, std::size_t len)
{
	body_.append(data, len);
}

void HttpRequest::releaseBody()
{
	std::string().swap(body_);
}

void HttpRequest::setBody(const std::string& body)
{
	body_ = body;
}

void HttpRequest::setChunked(bool is_chunked)
{
	is_chunked_ = is_chunked;
}

void HttpRequest::setHeader(const std::string& name, const std::string& value)
{
	headers_[toLower(name)] = value;
}
