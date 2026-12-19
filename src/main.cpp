/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   main.cpp                                           :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/07/31 17:53:46 by hermarti          #+#    #+#             */
/*   Updated: 2026/11/30 21:55:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "config/ServerConfig.hpp"
#include "lexer/Lexer.hpp"
#include "logger/Logger.hpp"
#include "parser/config/ConfigParser.hpp"
#include "server/Server.hpp"

static bool readConfigFile(const std::string& path, std::string& contents)
{
	std::ifstream input(path.c_str(), std::ios::in | std::ios::binary);
	if (!input.is_open())
	{
		return false;
	}
	std::ostringstream buffer;
	buffer << input.rdbuf();
	contents = buffer.str();
	return true;
}

int main(int argc, char* argv[])
{
	if (argc > 2)
	{
		Logger::error(
			"usage: ./webserv [config file] (default: config/default.conf)");
		return 1;
	}

	const char* config_path = argc == 2 ? argv[1] : "config/default.conf";
	std::string contents;
	if (!readConfigFile(config_path, contents))
	{
		Logger::error(std::string("cannot read ") + config_path);
		return 1;
	}

	try
	{
		Lexer lexer(contents);
		ConfigParser parser(lexer);
		std::vector<ServerConfig> configs = parser.parseConfig();
		if (configs.empty())
		{
			throw std::runtime_error("configuration has no server block");
		}
		Server server(configs);
		server.init();
		server.run();
	}
	catch (const std::exception& error)
	{
		Logger::error(error.what());
		return 1;
	}
	return 0;
}
