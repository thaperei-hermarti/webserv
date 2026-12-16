/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Reactor.cpp                                        :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:22:45 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:22:46 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/Reactor.hpp"
#include "logger/Logger.hpp"
#include "server/EventType.hpp"
#include "server/IEventHandler.hpp"
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <sys/epoll.h>
#include <unistd.h>
#include <vector>

Reactor::Reactor() : epoll_fd_(epoll_create(1))
{
	if (epoll_fd_ < 0 || fcntl(epoll_fd_, F_SETFD, FD_CLOEXEC) == -1)
	{
		Logger::error(std::string("epoll_create: ") + strerror(errno));
		exit(EXIT_FAILURE);
	}
	events_.resize(MAX_EVENTS);
}

Reactor::~Reactor()
{
	while (!owned_.empty())
	{
		IEventHandler* handler = owned_.back();
		owned_.pop_back();
		delete handler;
	}
	reapRetired();
	if (epoll_fd_ >= 0)
	{
		close(epoll_fd_);
	}
}

bool Reactor::isRegistered(int fd) const
{
	return handlers_.find(fd) != handlers_.end();
}

void Reactor::registerHandler(IEventHandler* handler, EventType event_type)
{
	struct epoll_event ev;

	ev.events = event_type;
	ev.data.ptr = handler;
	if (epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, handler->getFd(), &ev) == -1)
	{
		Logger::error(std::string("epoll_ctl_add: ") + strerror(errno));
	}
	else
	{
		HandlerEntry& entry = handlers_[handler->getFd()];
		entry.handler_ = handler;
		entry.events_ = event_type;
	}
}

void Reactor::registerOwnedHandler(IEventHandler* handler, EventType event_type)
{
	registerHandler(handler, event_type);
	if (isRegistered(handler->getFd()))
	{
		owned_.push_back(handler);
	}
	else
	{
		retired_.push_back(handler);
	}
}

void Reactor::unregisterHandler(int fd)
{
	std::map<int, HandlerEntry>::iterator it = handlers_.find(fd);

	if (it == handlers_.end())
	{
		return;
	}
	if (epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, NULL) == -1)
	{
		Logger::error(std::string("epoll_ctl_del: ") + strerror(errno));
		return;
	}
	IEventHandler* handler = it->second.handler_;
	handlers_.erase(it);
	for (std::vector<IEventHandler*>::iterator owned = owned_.begin();
		 owned != owned_.end();
		 ++owned)
	{
		if (*owned == handler)
		{
			owned_.erase(owned);
			retired_.push_back(handler);
			break;
		}
	}
}

void Reactor::reapRetired()
{
	for (std::size_t i = 0; i < retired_.size(); ++i)
	{
		delete retired_[i];
	}
	retired_.clear();
}

void Reactor::updateEvents(int fd, EventType event_type)
{
	std::map<int, HandlerEntry>::iterator it = handlers_.find(fd);

	if (it == handlers_.end())
	{
		return;
	}
	if (it->second.events_ == event_type)
	{
		return;
	}
	struct epoll_event ev;

	ev.events = event_type;
	ev.data.ptr = it->second.handler_;
	if (epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &ev) == -1)
	{
		Logger::error(std::string("epoll_ctl_mod: ") + strerror(errno));
	}
	else
	{
		it->second.events_ = event_type;
	}
}

int Reactor::eventMask(int fd) const
{
	std::map<int, HandlerEntry>::const_iterator it = handlers_.find(fd);

	if (it == handlers_.end())
	{
		return 0;
	}
	return it->second.events_;
}

void Reactor::sweepTimeouts(time_t now)
{
	std::vector<IEventHandler*> handlers;
	for (std::map<int, HandlerEntry>::const_iterator it = handlers_.begin();
		 it != handlers_.end();
		 ++it)
	{
		handlers.push_back(it->second.handler_);
	}
	for (std::vector<IEventHandler*>::const_iterator it = handlers.begin();
		 it != handlers.end();
		 ++it)
	{
		IEventHandler* handler = *it;
		if (handler->isTimedOut(now))
		{
			handler->handleTimeout();
		}
	}
}

void Reactor::run()
{
	while (true)
	{
		sweepTimeouts(time(NULL));
		reapRetired();
		int active_fds = waitForEvents();
		if (active_fds < 0)
		{
			if (errno != EINTR)
			{
				Logger::error(std::string("epoll_wait: ") + strerror(errno));
				return;
			}
		}
		else
		{
			dispatch(active_fds);
		}
	}
}

int Reactor::waitForEvents()
{
	return epoll_wait(
		epoll_fd_, &events_[0], static_cast<int>(events_.size()), 1000);
}

void Reactor::handleHangup(IEventHandler* handler)
{
	handler->handleReadEvent();
}

void Reactor::handleError(IEventHandler* handler)
{
	if (handler->getFd() >= 0)
	{
		std::ostringstream message;
		message << "EPOLLERR on fd " << handler->getFd();
		Logger::error(message.str());
	}
	handler->handleReadEvent();
}

void Reactor::dispatch(int active_fds)
{
	for (int n = 0; n < active_fds; n++)
	{
		IEventHandler* handler =
			static_cast<IEventHandler*>(events_[n].data.ptr);
		if (static_cast<bool>(events_[n].events & EPOLLIN))
		{
			handler->handleReadEvent();
		}
		if (static_cast<bool>(events_[n].events & EPOLLOUT))
		{
			handler->handleWriteEvent();
		}
		if (static_cast<bool>(events_[n].events & EPOLLHUP))
		{
			handleHangup(handler);
		}
		if (static_cast<bool>(events_[n].events & EPOLLERR))
		{
			handleError(handler);
		}
	}
}
