/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   Reactor.hpp                                        :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:18:08 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:18:09 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_SERVER_REACTOR_HPP
#define WEBSERV_SERVER_REACTOR_HPP

#include <map>
#include <sys/epoll.h>
#include <vector>

#include "server/EventType.hpp"
#include "server/IEventHandler.hpp"

class Reactor
{
  public:
	Reactor();
	~Reactor();

	bool isRegistered(int fd) const;
	void registerHandler(IEventHandler* handler, EventType event_type);
	void registerOwnedHandler(IEventHandler* handler, EventType event_type);
	void unregisterHandler(int fd);
	void updateEvents(int fd, EventType event_type);
	int eventMask(int fd) const;
	void sweepTimeouts(time_t now);
	void run();

  private:
	Reactor(const Reactor& other);
	Reactor& operator=(const Reactor& other);

	static void handleError(IEventHandler* handler);
	static void handleHangup(IEventHandler* handler);
	int waitForEvents();
	void dispatch(int active_fds);
	void reapRetired();

	struct HandlerEntry
	{
		IEventHandler* handler_;
		int events_;
	};
	std::map<int, HandlerEntry> handlers_;
	std::vector<IEventHandler*> owned_;
	std::vector<IEventHandler*> retired_;
	int epoll_fd_;
	std::vector<struct epoll_event> events_;
	static const int MAX_EVENTS = 10;
};

#endif
