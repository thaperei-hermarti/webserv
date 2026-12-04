/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   HttpRequestParser.cpp                              :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:21:44 by hermarti          #+#    #+#             */
/*   Updated: 2026/12/04 00:00:00 by herom-s          ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "parser/request/HttpRequestParser.hpp"
#include <cctype>
#include <cstddef>
// trim to " Host " => "Host"
static std::string trim(const std::string& str)
{
	std::size_t first = str.find_first_not_of(" \t");
	if (first == std::string::npos)
	{
		return "";
	}
	std::size_t last = str.find_last_not_of(" \t");
	return str.substr(first, last - first + 1);
}

static std::size_t hexValue(char c)
{
	if (c >= '0' && c <= '9')
	{
		return static_cast<std::size_t>(c - '0');
	}
	if (c >= 'a' && c <= 'f')
	{
		return static_cast<std::size_t>(c - 'a' + 10);
	}
	return static_cast<std::size_t>(c - 'A' + 10);
}

HttpRequestParser::HttpRequestParser(std::size_t max_body_size)
	: buffer_(), cursor_(0), body_remaining_(0), consumed_(0), chunked_(false),
	  error_status_(400), state_(REQUEST_LINE), max_body_size_(max_body_size),
	  request_()
{
}

HttpRequestParser::~HttpRequestParser()
{
}

HttpRequestParser::HttpRequestParser(const HttpRequestParser& other)
	: buffer_(other.buffer_), cursor_(other.cursor_),
	  body_remaining_(other.body_remaining_), consumed_(other.consumed_),
	  chunked_(other.chunked_), error_status_(other.error_status_),
	  state_(other.state_), max_body_size_(other.max_body_size_),
	  request_(other.request_)
{
}

HttpRequestParser& HttpRequestParser::operator=(const HttpRequestParser& other)
{
	if (this != &other)
	{
		buffer_ = other.buffer_;
		cursor_ = other.cursor_;
		body_remaining_ = other.body_remaining_;
		consumed_ = other.consumed_;
		chunked_ = other.chunked_;
		error_status_ = other.error_status_;
		state_ = other.state_;
		max_body_size_ = other.max_body_size_;
		request_ = other.request_;
	}
	return *this;
}

/*
 ** acumulation in buffer_
 ** cursor_ to already consumation
 ** erase(0, cursor) in the end of feed
 */

void HttpRequestParser::feed(const char* data, std::size_t len)
{
	if (len == 0 || state_ == ERROR || state_ == DONE)
	{
		return;
	}
	buffer_.append(data, len);
	while (state_ != ERROR && state_ != DONE)
	{
		std::size_t before = cursor_;
		switch (state_)
		{
			case REQUEST_LINE:
				parseRequestLine();
				break;
			case HEADERS:
				parseHeaders();
				break;
			case BODY:
				if (chunked_)
				{
					unchunkBody();
				}
				else
				{
					parseBody();
				}
				break;
			default:
				break;
		}
		if (cursor_ == before)
		{
			break;
		}
	}
	if (cursor_ > 0)
	{
		consumed_ += cursor_;
		buffer_.erase(0, cursor_);
		cursor_ = 0;
	}
}

bool HttpRequestParser::isComplete() const
{
	return state_ == DONE;
}

bool HttpRequestParser::isError() const
{
	return state_ == ERROR;
}

bool HttpRequestParser::headersComplete() const
{
	return state_ == BODY || state_ == DONE;
}

HttpRequest& HttpRequestParser::getRequest()
{
	return request_;
}

bool HttpRequestParser::isEmptyHeaderBlock() const
{
	if (buffer_.size() < cursor_ + 2)
	{
		return false;
	}
	if (buffer_[cursor_] != '\r' || buffer_[cursor_ + 1] != '\n')
	{
		return false;
	}
	if (cursor_ == 0)
	{
		return true;
	}
	return cursor_ >= 2 && buffer_[cursor_ - 2] == '\r' &&
		   buffer_[cursor_ - 1] == '\n';
}

// 3 topkens; Extra spcace (void method) or missing token => ERROr;

void HttpRequestParser::parseRequestLine()
{
	std::size_t end = buffer_.find("\r\n", cursor_);
	if (end == std::string::npos)
	{
		if (consumed_ + buffer_.size() > MAX_HEADER_BYTES)
		{
			error_status_ = 400;
			state_ = ERROR;
			return;
		}
		return;
	}
	if (consumed_ + end + 2 > MAX_HEADER_BYTES)
	{
		error_status_ = 400;
		state_ = ERROR;
		return;
	}
	std::string line = buffer_.substr(cursor_, end - cursor_);
	std::size_t first = line.find(' ');
	std::size_t second = line.find(' ', first + 1);
	if (first == std::string::npos || second == std::string::npos ||
		line.find(' ', second + 1) != std::string::npos)
	{
		state_ = ERROR;
		return;
	}
	request_.setMethod(line.substr(0, first));
	request_.setUri(line.substr(first + 1, second - first - 1));
	request_.setVersion(line.substr(second + 1));
	cursor_ = end + 2;
	state_ = HEADERS;
}

void HttpRequestParser::parseHeaders()
{
	if (isEmptyHeaderBlock())
	{
		if (consumed_ + cursor_ + 2 > MAX_HEADER_BYTES)
		{
			error_status_ = 400;
			state_ = ERROR;
			return;
		}
		cursor_ += 2;
		if (request_.getVersion() == "HTTP/1.1" &&
			request_.getHeader("host").empty())
		{
			state_ = ERROR;
			return;
		}
		state_ = DONE;
		return;
	}
	std::size_t end = buffer_.find("\r\n\r\n", cursor_);
	if (end == std::string::npos)
	{
		if (consumed_ + buffer_.size() > MAX_HEADER_BYTES)
		{
			error_status_ = 400;
			state_ = ERROR;
			return;
		}
		return;
	}
	if (consumed_ + end + 4 > MAX_HEADER_BYTES)
	{
		error_status_ = 400;
		state_ = ERROR;
		return;
	}
	std::size_t pos = cursor_;
	while (pos < end)
	{
		std::size_t line_end = buffer_.find("\r\n", pos);
		if (line_end == std::string::npos || line_end > end)
		{
			break;
		}
		std::string line = buffer_.substr(pos, line_end - pos);
		std::size_t colon = line.find(':');
		if (colon == std::string::npos)
		{
			state_ = ERROR;
			return;
		}
		request_.setHeader(trim(line.substr(0, colon)),
						   trim(line.substr(colon + 1)));
		pos = line_end + 2;
	}
	cursor_ = end + 4;
	if (request_.getVersion() == "HTTP/1.1" &&
		request_.getHeader("host").empty())
	{
		state_ = ERROR;
		return;
	}
	if (request_.getHeaders().count("content-length") > 0)
	{
		const std::string& value = request_.getHeader("content-length");
		if (value.empty() ||
			value.find_first_not_of("0123456789") != std::string::npos)
		{
			state_ = ERROR;
			return;
		}
		std::size_t length = 0;
		const std::size_t limit_quotient = max_body_size_ / 10;
		const std::size_t limit_remainder = max_body_size_ % 10;
		for (std::size_t i = 0; i < value.size(); ++i)
		{
			const std::size_t digit = static_cast<std::size_t>(value[i] - '0');
			if (length > limit_quotient ||
				(length == limit_quotient && digit > limit_remainder))
			{
				error_status_ = 413;
				state_ = ERROR;
				return;
			}
			length = (length * 10) + digit;
		}
		body_remaining_ = length;
		if (length == 0)
		{
			state_ = DONE;
		}
		else
		{
			state_ = BODY;
		}
		return;
	}
	if (request_.getHeader("transfer-encoding") == "chunked")
	{
		chunked_ = true;
		request_.setChunked(true);
		state_ = BODY;
		return;
	}
	state_ = DONE;
}

void HttpRequestParser::parseBody()
{
	if (buffer_.size() - cursor_ < body_remaining_)
	{
		return;
	}
	request_.setBody(buffer_.substr(cursor_, body_remaining_));
	cursor_ += body_remaining_;
	state_ = DONE;
}

void HttpRequestParser::unchunkBody()
{
	std::size_t line_end = buffer_.find("\r\n", cursor_);
	if (line_end == std::string::npos)
	{
		return;
	}
	std::string size_line = buffer_.substr(cursor_, line_end - cursor_);
	std::size_t size = 0;
	std::size_t i = 0;
	const std::size_t limit_quotient = max_body_size_ / 16;
	const std::size_t limit_remainder = max_body_size_ % 16;
	for (; i < size_line.size(); ++i)
	{
		char c = size_line[i];
		if (c == ';')
			break;
		if (!std::isxdigit(static_cast<unsigned char>(c)))
		{
			state_ = ERROR;
			return;
		}
		const std::size_t digit = hexValue(c);
		if (size > limit_quotient ||
			(size == limit_quotient && digit > limit_remainder))
		{
			error_status_ = 413;
			state_ = ERROR;
			return;
		}
		size = (size * 16) + digit;
	}
	if (i == 0)
	{
		state_ = ERROR;
		return;
	}
	if (size != 0 && size > max_body_size_ - request_.getBody().size())
	{
		error_status_ = 413;
		state_ = ERROR;
		return;
	}
	const std::size_t data_start = line_end + 2;
	const std::size_t available = buffer_.size() - data_start;
	if (size == 0)
	{
		if (available < 2)
		{
			return;
		}
		if (buffer_[data_start] != '\r' || buffer_[data_start + 1] != '\n')
		{
			state_ = ERROR;
			return;
		}
		cursor_ = data_start + 2;
		state_ = DONE;
		return;
	}
	if (size > available || available - size < 2)
	{
		return;
	}
	if (buffer_[data_start + size] != '\r' ||
		buffer_[data_start + size + 1] != '\n')
	{
		state_ = ERROR;
		return;
	}
	request_.setBody(request_.getBody() + buffer_.substr(data_start, size));
	cursor_ = data_start + size + 2;
}

std::size_t HttpRequestParser::consumed() const
{
	return consumed_;
}

void HttpRequestParser::reset()
{
	buffer_.clear();
	cursor_ = 0;
	body_remaining_ = 0;
	chunked_ = false;
	state_ = REQUEST_LINE;
	request_ = HttpRequest();
	consumed_ = 0;
	error_status_ = 400;
}

int HttpRequestParser::errorStatus() const
{
	return error_status_;
}
