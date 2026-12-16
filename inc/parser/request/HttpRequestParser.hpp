/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   HttpRequestParser.hpp                              :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:16:46 by hermarti          #+#    #+#             */
/*   Updated: 2026/12/04 00:00:00 by herom-s          ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_PARSER_REQUEST_HTTPREQUESTPARSER_HPP
#define WEBSERV_PARSER_REQUEST_HTTPREQUESTPARSER_HPP

#include <cstddef>
#include <string>

#include "http/request/HttpRequest.hpp"

enum ParseState
{
	REQUEST_LINE,
	HEADERS,
	BODY,
	DONE,
	ERROR
};

class HttpRequestParser
{
  public:
	explicit HttpRequestParser(std::size_t max_body_size);
	~HttpRequestParser();
	HttpRequestParser(const HttpRequestParser& other);
	HttpRequestParser& operator=(const HttpRequestParser& other);

	void feed(const char* data, std::size_t len);
	bool isComplete() const;
	bool isError() const;
	bool headersComplete() const;
	HttpRequest& getRequest();
	std::size_t consumed() const;
	void reset();
	int errorStatus() const;

  private:
	static const std::size_t MAX_HEADER_BYTES = 8192;
	bool isEmptyHeaderBlock() const;
	void parseRequestLine();
	void parseHeaders();
	void unchunkBody();
	void parseBody();

	std::string buffer_;
	std::size_t cursor_;
	std::size_t body_remaining_;
	std::size_t consumed_;
	bool chunked_;
	int error_status_;

	ParseState state_;
	std::size_t max_body_size_;
	HttpRequest request_;
};

#endif
