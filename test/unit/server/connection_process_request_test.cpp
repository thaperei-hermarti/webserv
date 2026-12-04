/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   connection_process_request_test.cpp              :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/11/18 00:00:00 by hermarti          #+#    #+#             */
/*   Updated: 2026/11/18 00:00:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "config/ServerConfig.hpp"
#include "http/response/HttpResponse.hpp"
#include "server/Connection.hpp"
#include "server/Reactor.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
const char* const kSimpleGet = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
const char* const kSecondGet =
	"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n";
const char* const kThirdGet =
	"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n";

// Owns a socketpair whose first end is handed to Connection.
class PairFds
{
  public:
	PairFds() : ok_(false)
	{
		if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds_) == 0)
		{
			ok_ = true;
		}
		else
		{
			fds_[0] = -1;
			fds_[1] = -1;
		}
	}

	~PairFds()
	{
		closeEnd(fds_[0]);
		closeEnd(fds_[1]);
	}

	bool ok() const
	{
		return ok_;
	}

	int read_end() const
	{
		return fds_[0];
	}

	int client_end() const
	{
		return fds_[1];
	}

  private:
	PairFds(const PairFds& other);
	PairFds& operator=(const PairFds& other);

	static void closeEnd(int& fd)
	{
		if (fd < 0)
		{
			return;
		}
		if (::close(fd) == -1 && errno != EBADF)
		{
			// Connection may already have closed its own end.
		}
		fd = -1;
	}

	int fds_[2];
	bool ok_;
};

bool setNonBlocking(int fd)
{
	const int flags = ::fcntl(fd, F_GETFL, 0);
	if (flags == -1)
	{
		return false;
	}
	return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
}

bool writeAll(int fd, const std::string& data)
{
	std::size_t sent = 0;

	while (sent < data.size())
	{
		const ssize_t written =
			::write(fd, data.data() + sent, data.size() - sent);
		if (written <= 0)
		{
			return false;
		}
		sent += static_cast<std::size_t>(written);
	}
	return true;
}

std::size_t countOccurrences(const std::string& haystack,
							 const std::string& needle)
{
	std::size_t count = 0;
	std::size_t at = haystack.find(needle);

	while (at != std::string::npos)
	{
		++count;
		at = haystack.find(needle, at + needle.size());
	}
	return count;
}
} // namespace

class ConnectionProcessRequestTest : public ::testing::Test
{
  protected:
	ConnectionProcessRequestTest() : connection_(nullptr)
	{
	}

	void SetUp() override
	{
		ASSERT_TRUE(pair_.ok()) << std::strerror(errno);
		ASSERT_TRUE(setNonBlocking(pair_.read_end())) << std::strerror(errno);
		LocationConfig root;
		root.path_ = "/";
		root.root_ = "www";
		config_.locations_.push_back(root);

		LocationConfig submit;
		submit.path_ = "/submit";
		submit.redirect_ = "302 /";
		config_.locations_.push_back(submit);

		connection_ = new Connection(pair_.read_end(), config_, reactor_);
	}

	void TearDown() override
	{
		delete connection_;
		connection_ = nullptr;
	}

	// One client write followed by one readable event, like Reactor would do.
	void deliver(const std::string& data)
	{
		ASSERT_TRUE(writeAll(pair_.client_end(), data)) << std::strerror(errno);
		connection_->handleReadEvent();
	}

	Connection& connection()
	{
		return *connection_;
	}

	Reactor& reactor()
	{
		return reactor_;
	}

  private:
	PairFds pair_;
	ServerConfig config_;
	Reactor reactor_;
	Connection* connection_;
};

// Scenario: a complete request is routed successfully.
//   Given : a valid GET request
//   When  : the read event processes it
//   Then  : the routed response is stored and its bytes are queued
TEST_F(ConnectionProcessRequestTest,
	   CompleteRequestStoresAndQueuesARoutedResponse)
{
	deliver(kSimpleGet);

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(200, response->getStatusCode());
	EXPECT_TRUE(connection().getInBuffer().empty());
	EXPECT_EQ(response->toString(), connection().getOutBuffer());
	EXPECT_TRUE(connection().wantsWrite());
	EXPECT_NE(-1, connection().getFd());
}

// Scenario: the queued response must be the byte-exact serialization.
//   Given : a valid GET request routed to the static index fixture
//   When  : the read event processes it
//   Then  : out_buffer_ contains the complete serialized response
TEST_F(ConnectionProcessRequestTest,
	   CompleteRequestQueuesExactSerializedResponse)
{
	deliver(kSimpleGet);

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(response->toString(), connection().getOutBuffer());
	EXPECT_NE(std::string::npos,
			  connection().getOutBuffer().find("HTTP/1.1 200 OK\r\n"));
	EXPECT_NE(
		std::string::npos,
		connection().getOutBuffer().find("\r\nContent-Type: text/html\r\n"));
}

// Scenario: queued bytes must arm EPOLLOUT through queueOutput().
//   Given : a registered connection waiting on READ
//   When  : a complete request queues its response
//   Then  : the reactor watches READ_WRITE, not READ only
TEST_F(ConnectionProcessRequestTest, CompleteRequestArmsWriteInterest)
{
	reactor().registerHandler(&connection(), READ);

	deliver(kSimpleGet);

	EXPECT_EQ(EPOLLIN | EPOLLOUT, reactor().eventMask(connection().getFd()));
}

TEST_F(ConnectionProcessRequestTest, IncompleteRequestWaitsForMoreBytes)
{
	const std::string partial = "GET / HTTP/1.1\r\nHost: local";
	deliver(partial);

	EXPECT_EQ(nullptr, connection().getCurrentResponse());
	EXPECT_EQ(partial, connection().getInBuffer());
	EXPECT_TRUE(connection().getOutBuffer().empty());
	EXPECT_NE(-1, connection().getFd());
}

// Scenario: two requests arrive in one read, with no further traffic.
//   Given : a client writes two complete requests in a single segment
//   When  : the one readable event is handled
//   Then  : both requests are answered without waiting for another event
TEST_F(ConnectionProcessRequestTest, PipelinedRequestsAreAllAnsweredInOneRead)
{
	deliver(std::string(kSimpleGet) + kSecondGet);

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(200, response->getStatusCode());
	EXPECT_TRUE(connection().getInBuffer().empty());
	EXPECT_EQ(
		2u,
		countOccurrences(connection().getOutBuffer(), "HTTP/1.1 200 OK\r\n"));
	EXPECT_TRUE(connection().wantsWrite());
}

// Scenario: a pipelined batch is followed by a later, separate request.
//   Given : two requests in one segment, then a third one afterwards
//   When  : each readable event is handled
//   Then  : all three requests are answered in order and nothing stays buffered
TEST_F(ConnectionProcessRequestTest, PipelinedAndLaterRequestsAreAllAnswered)
{
	deliver(std::string(kSimpleGet) + kSecondGet);
	deliver(kThirdGet);

	EXPECT_TRUE(connection().getInBuffer().empty());
	EXPECT_EQ(
		3u,
		countOccurrences(connection().getOutBuffer(), "HTTP/1.1 200 OK\r\n"));
}

// Scenario: the client asks for the connection to be closed.
//   Given : a request carrying "Connection: close"
//   When  : the queued response is flushed
//   Then  : the server answers with "Connection: close" and closes the socket
TEST_F(ConnectionProcessRequestTest,
	   ConnectionCloseRequestClosesAfterTheResponseFlushes)
{
	deliver("GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n");

	ASSERT_NE(nullptr, connection().getCurrentResponse());
	EXPECT_NE(std::string::npos,
			  connection().getOutBuffer().find("\r\nConnection: close\r\n"));

	connection().handleWriteEvent();

	EXPECT_EQ(-1, connection().getFd());
	EXPECT_EQ(CLOSED, connection().getState());
	EXPECT_TRUE(connection().getOutBuffer().empty());
}

// Scenario: a default HTTP/1.1 request keeps the connection reusable.
//   Given : a request without any Connection header
//   When  : the queued response is flushed
//   Then  : the server advertises keep-alive and keeps the socket open
TEST_F(ConnectionProcessRequestTest,
	   KeepAliveRequestStaysOpenAfterTheResponseFlushes)
{
	deliver(kSimpleGet);

	ASSERT_NE(nullptr, connection().getCurrentResponse());
	EXPECT_NE(
		std::string::npos,
		connection().getOutBuffer().find("\r\nConnection: keep-alive\r\n"));

	connection().handleWriteEvent();

	EXPECT_NE(-1, connection().getFd());
	EXPECT_NE(CLOSED, connection().getState());
	EXPECT_TRUE(connection().getOutBuffer().empty());
}

// Scenario: HTTP/1.0 defaults to closing unless keep-alive is requested.
//   Given : a bare HTTP/1.0 request
//   When  : the response is produced
//   Then  : it carries "Connection: close" and the socket closes after flush
TEST_F(ConnectionProcessRequestTest, Http10RequestClosesByDefault)
{
	deliver("GET / HTTP/1.0\r\nHost: localhost\r\n\r\n");

	ASSERT_NE(nullptr, connection().getCurrentResponse());
	EXPECT_NE(std::string::npos,
			  connection().getOutBuffer().find("\r\nConnection: close\r\n"));

	connection().handleWriteEvent();

	EXPECT_EQ(-1, connection().getFd());
	EXPECT_EQ(CLOSED, connection().getState());
}

// Scenario: a close request followed by pipelined bytes.
//   Given : "Connection: close" and a second request in the same segment
//   When  : the readable event is handled
//   Then  : only the closing request is answered; the pipeline is dropped
TEST_F(ConnectionProcessRequestTest, CloseRequestDropsTheRestOfThePipeline)
{
	deliver(std::string("GET / HTTP/1.1\r\nHost: localhost\r\n"
						"Connection: close\r\n\r\n") +
			kSecondGet);

	EXPECT_EQ(
		1u,
		countOccurrences(connection().getOutBuffer(), "HTTP/1.1 200 OK\r\n"));
	EXPECT_EQ(std::string(kSecondGet), connection().getInBuffer());

	connection().handleWriteEvent();

	EXPECT_EQ(-1, connection().getFd());
	EXPECT_EQ(CLOSED, connection().getState());
}

// Scenario: two responses are produced on separate read events.
//   Given : a first request has already queued its serialized response
//   When  : a second request is processed
//   Then  : the second response is appended, not replacing the first
TEST_F(ConnectionProcessRequestTest, SecondResponseAppendsToQueuedOutput)
{
	deliver(kSimpleGet);
	const HttpResponse* first = connection().getCurrentResponse();
	ASSERT_NE(nullptr, first);
	const std::string first_bytes = first->toString();
	ASSERT_EQ(first_bytes, connection().getOutBuffer());

	deliver(kSecondGet);
	const HttpResponse* second = connection().getCurrentResponse();
	ASSERT_NE(nullptr, second);
	EXPECT_EQ(first_bytes + second->toString(), connection().getOutBuffer());
}

TEST_F(ConnectionProcessRequestTest, MalformedRequestLineQueuesABadRequest)
{
	deliver("GET /\r\n\r\n");

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(400, response->getStatusCode());
	EXPECT_TRUE(connection().getInBuffer().empty());
	EXPECT_EQ(response->toString(), connection().getOutBuffer());
	EXPECT_TRUE(connection().wantsWrite());
	EXPECT_NE(-1, connection().getFd());
}

TEST_F(ConnectionProcessRequestTest, MissingHostQueuesABadRequest)
{
	deliver("GET / HTTP/1.1\r\n\r\n");

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(400, response->getStatusCode());
	EXPECT_EQ(response->toString(), connection().getOutBuffer());
	EXPECT_TRUE(connection().wantsWrite());
	EXPECT_NE(-1, connection().getFd());
}

TEST_F(ConnectionProcessRequestTest, RequestWithBodyIsFullyConsumedAndQueued)
{
	const std::string request = "POST /submit HTTP/1.1\r\nHost: localhost\r\n"
								"Content-Length: 4\r\n\r\nbody";
	deliver(request);

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(302, response->getStatusCode());
	EXPECT_TRUE(connection().getInBuffer().empty());
	EXPECT_EQ(response->toString(), connection().getOutBuffer());
	EXPECT_NE(std::string::npos,
			  connection().getOutBuffer().find("\r\nLocation: /\r\n"));
	EXPECT_TRUE(connection().wantsWrite());
}

TEST_F(ConnectionProcessRequestTest,
	   BodyAboveTheConfiguredLimitQueuesPayloadTooLarge)
{
	ServerConfig limited;
	limited.client_max_body_size_ = 10;
	PairFds body_pair;
	ASSERT_TRUE(body_pair.ok()) << std::strerror(errno);
	ASSERT_TRUE(setNonBlocking(body_pair.read_end())) << std::strerror(errno);
	Connection limited_connection(body_pair.read_end(), limited, reactor());

	const std::string request = "POST /upload HTTP/1.1\r\nHost: localhost\r\n"
								"Content-Length: 11\r\n\r\n" +
								std::string(11, 'x');
	ASSERT_TRUE(writeAll(body_pair.client_end(), request))
		<< std::strerror(errno);
	limited_connection.handleReadEvent();

	const HttpResponse* response = limited_connection.getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(413, response->getStatusCode());
	EXPECT_EQ(response->toString(), limited_connection.getOutBuffer());
	EXPECT_TRUE(limited_connection.wantsWrite());
	EXPECT_NE(-1, limited_connection.getFd());
}
