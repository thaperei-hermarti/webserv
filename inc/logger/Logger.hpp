/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Logger.hpp                                         :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: thaperei <thaperei@student.42.fr>          +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/10/11 15:31:54 by thaperei          #+#    #+#             */
/*   Updated: 2026/10/11 15:31:55 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_LOGGER_LOGGER_HPP
#define WEBSERV_LOGGER_LOGGER_HPP

#include <string>

class Logger
{
  public:
	enum Level
	{
		DEBUG,
		INFO,
		WARNING,
		ERROR
	};

	static void log(Level level, const std::string& message);
	static void debug(const std::string& message);
	static void info(const std::string& message);
	static void warning(const std::string& message);
	static void error(const std::string& message);

  private:
	Logger();
};

#endif
