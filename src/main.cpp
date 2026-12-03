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
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "config/ServerConfig.hpp"
#include "lexer/Lexer.hpp"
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
	if (argc != 2)
	{
		std::cerr << "usage: ./webserv <config file>" << '\n';
		return 1;
	}

	std::string contents;
	if (!readConfigFile(argv[1], contents))
	{
		std::cerr << "webserv: cannot read " << argv[1] << '\n';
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
		std::cerr << "webserv: " << error.what() << '\n';
		return 1;
	}
	return 0;
}
