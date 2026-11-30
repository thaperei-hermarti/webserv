/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Server.cpp                                         :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:22:58 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:22:58 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/Server.hpp"

#include "server/Acceptor.hpp"

#include <csignal>
#include <sstream>
#include <stdexcept>

Server::Server(const std::vector<ServerConfig>& configs) : configs_(configs)
{
}

Server::~Server()
{
	for (std::vector<Acceptor*>::const_iterator it = acceptors_.begin();
		 it != acceptors_.end();
		 ++it)
	{
		delete *it;
	}
}

Server::Server(const Server& other)
	: acceptors_(other.acceptors_), configs_(other.configs_),
	  cgi_registry_(other.cgi_registry_),
	  session_manager_(other.session_manager_)
{
}

Server& Server::operator=(const Server& other)
{
	if (this != &other)
	{
		acceptors_ = other.acceptors_;
		configs_ = other.configs_;
		cgi_registry_ = other.cgi_registry_;
		session_manager_ = other.session_manager_;
	}
	return *this;
}

void Server::ignoreSigPipe()
{
	signal(SIGPIPE, SIG_IGN);
}

void Server::init()
{
	ignoreSigPipe();
	for (std::size_t i = 0; i < configs_.size(); ++i)
	{
		ServerConfig& config = configs_[i];
		for (std::size_t j = 0; j < config.ports_.size(); ++j)
		{
			Acceptor* acceptor =
				new Acceptor(config.host_, config.ports_[j], config, reactor_);
			if (acceptor->getFd() < 0)
			{
				delete acceptor;
				std::ostringstream message;
				message << "unable to listen on " << config.host_ << ':'
						<< config.ports_[j];
				throw std::runtime_error(message.str());
			}
			acceptors_.push_back(acceptor);
		}
	}
}

void Server::run()
{
	reactor_.run();
}
