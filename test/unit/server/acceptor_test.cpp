/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   acceptor_test.cpp                                  :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:24:57 by hermarti          #+#    #+#             */
/*   Updated: 2026/10/05 00:00:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "config/ServerConfig.hpp"
#include "server/Acceptor.hpp"
#include "server/Reactor.hpp"

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
int countOpenFds()
{
	DIR* dir = ::opendir("/proc/self/fd");
	if (dir == NULL)
	{
		return -1;
	}
	int count = 0;
	struct dirent* entry;
	while ((entry = ::readdir(dir)) != NULL)
	{
		if (entry->d_name[0] != '.')
		{
			++count;
		}
	}
	::closedir(dir);
	return count - 1;
}

class ScopedFdLimit
{
  public:
	explicit ScopedFdLimit(rlim_t soft) : saved_(), active_(false)
	{
		if (::getrlimit(RLIMIT_NOFILE, &saved_) == 0)
		{
			struct rlimit lowered = saved_;
			lowered.rlim_cur = soft;
			active_ = ::setrlimit(RLIMIT_NOFILE, &lowered) == 0;
		}
	}

	~ScopedFdLimit()
	{
		if (active_)
		{
			::setrlimit(RLIMIT_NOFILE, &saved_);
		}
	}

	bool active() const
	{
		return active_;
	}

  private:
	ScopedFdLimit(const ScopedFdLimit& other);
	ScopedFdLimit& operator=(const ScopedFdLimit& other);

	struct rlimit saved_;
	bool active_;
};
} // namespace

TEST(AcceptorTest, CreatesANonBlockingListeningSocket)
{
	Reactor reactor;
	ServerConfig config;
	Acceptor acceptor("127.0.0.1", 0, config, reactor);

	int fd = acceptor.getFd();
	ASSERT_GE(fd, 0);

	int flags = fcntl(fd, F_GETFL, 0);
	ASSERT_NE(-1, flags);
	EXPECT_NE(0, flags & O_NONBLOCK);

	int accepting = 0;
	socklen_t length = sizeof(accepting);
	ASSERT_EQ(0,
			  getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &accepting, &length));
	EXPECT_EQ(1, accepting);
}

TEST(AcceptorTest, SetsReuseAddressBeforeBinding)
{
	Reactor reactor;
	ServerConfig config;
	Acceptor acceptor("127.0.0.1", 0, config, reactor);

	int fd = acceptor.getFd();
	ASSERT_GE(fd, 0);

	int reuse = 0;
	socklen_t length = sizeof(reuse);
	ASSERT_EQ(0, getsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, &length));
	EXPECT_EQ(1, reuse);
}

TEST(AcceptorTest, IsReachableThroughTheBoundEndpoint)
{
	Reactor reactor;
	ServerConfig config;
	Acceptor acceptor("127.0.0.1", 0, config, reactor);

	int fd = acceptor.getFd();
	ASSERT_GE(fd, 0);

	struct sockaddr_in address;
	socklen_t length = sizeof(address);
	ASSERT_EQ(
		0,
		getsockname(fd, reinterpret_cast<struct sockaddr*>(&address), &length));
	EXPECT_NE(0, ntohs(address.sin_port));

	int client = socket(AF_INET, SOCK_STREAM, 0);
	ASSERT_GE(client, 0);
	EXPECT_EQ(
		0,
		connect(client, reinterpret_cast<struct sockaddr*>(&address), length));
	close(client);
}

TEST(AcceptorTest, NeverWantsWriteEvents)
{
	Reactor reactor;
	ServerConfig config;
	Acceptor acceptor("127.0.0.1", 0, config, reactor);

	EXPECT_FALSE(acceptor.wantsWrite());
}

// Scenario: the descriptor table is full when a client is already queued.
//   Given : one pending connection and a soft RLIMIT_NOFILE equal to the
//           number of open descriptors
//   When  : the readable event asks the acceptor to accept
//   Then  : the reserved descriptor is spent to accept and drop that client,
//           so the call returns instead of spinning and the listener survives
TEST(AcceptorTest, DropsOnePendingClientWhenTheDescriptorTableIsFull)
{
	Reactor reactor;
	ServerConfig config;
	Acceptor acceptor("127.0.0.1", 0, config, reactor);
	ASSERT_GE(acceptor.getFd(), 0);

	struct sockaddr_in address;
	socklen_t length = sizeof(address);
	ASSERT_EQ(0,
			  getsockname(acceptor.getFd(),
						  reinterpret_cast<struct sockaddr*>(&address),
						  &length));

	int client = ::socket(AF_INET, SOCK_STREAM, 0);
	ASSERT_GE(client, 0);
	ASSERT_EQ(0,
			  ::connect(client,
						reinterpret_cast<struct sockaddr*>(&address),
						length));

	const int open_fds = countOpenFds();
	ASSERT_GT(open_fds, 0);
	{
		ScopedFdLimit full(static_cast<rlim_t>(open_fds));
		ASSERT_TRUE(full.active()) << std::strerror(errno);

		acceptor.handleReadEvent();
	}

	int flags = ::fcntl(client, F_GETFL, 0);
	ASSERT_NE(-1, flags);
	ASSERT_NE(-1, ::fcntl(client, F_SETFL, flags | O_NONBLOCK));

	char byte = 0;
	EXPECT_EQ(0, ::recv(client, &byte, 1, 0))
		<< "the pending client must have been accepted and dropped";
	EXPECT_GE(acceptor.getFd(), 0) << "the listener must survive EMFILE";

	::close(client);
}
