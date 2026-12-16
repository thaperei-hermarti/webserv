/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Logger.cpp                                         :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: thaperei <thaperei@student.42.fr>          +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/11/18 19:25:45 by thaperei          #+#    #+#             */
/*   Updated: 2026/11/18 19:25:46 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "logger/Logger.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <unistd.h>

static int minimumLevel()
{
	static int cached = -1;
	if (cached != -1)
	{
		return cached;
	}
	cached = Logger::INFO;
	const char* value = std::getenv("WEBSERV_LOG_LEVEL");
	if (value == NULL)
	{
		return cached;
	}
	if (std::strcmp(value, "DEBUG") == 0)
	{
		cached = Logger::DEBUG;
	}
	else if (std::strcmp(value, "INFO") == 0)
	{
		cached = Logger::INFO;
	}
	else if (std::strcmp(value, "WARNING") == 0)
	{
		cached = Logger::WARNING;
	}
	else if (std::strcmp(value, "ERROR") == 0)
	{
		cached = Logger::ERROR;
	}
	else if (std::strcmp(value, "OFF") == 0)
	{
		cached = Logger::ERROR + 1;
	}
	return cached;
}

static const char* getLevelName(Logger::Level level)
{
	switch (level)
	{
		case Logger::DEBUG:
			return "DEBUG";
		case Logger::INFO:
			return "INFO";
		case Logger::WARNING:
			return "WARNING";
		case Logger::ERROR:
			return "ERROR";
	}
	return "UNKNOWN";
}

static const char* getLevelColor(Logger::Level level)
{
	switch (level)
	{
		case Logger::DEBUG:
			return "\033[36m";
		case Logger::INFO:
			return "\033[32m";
		case Logger::WARNING:
			return "\033[33m";
		case Logger::ERROR:
			return "\033[31m";
	}
	return "\033[0m";
}

void Logger::log(Level level, const std::string& message)
{
	if (static_cast<int>(level) < minimumLevel())
	{
		return;
	}
	const bool USE_COLOR = isatty(STDERR_FILENO) != 0;
	if (USE_COLOR)
	{
		std::cerr << getLevelColor(level);
	}
	std::cerr << "[" << getLevelName(level) << "]";
	if (USE_COLOR)
	{
		std::cerr << "\033[0m";
	}
	std::cerr << " " << message << '\n';
}

void Logger::debug(const std::string& message)
{
	log(DEBUG, message);
}

void Logger::info(const std::string& message)
{
	log(INFO, message);
}

void Logger::warning(const std::string& message)
{
	log(WARNING, message);
}

void Logger::error(const std::string& message)
{
	log(ERROR, message);
}
