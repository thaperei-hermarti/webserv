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
#include <exception>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace
{
const char* const kSimpleGet = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
const char* const kSecondGet =
	"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n";
const char* const kThirdGet =
	"GET /index.html HTTP/1.1\r\nHost: localhost\r\n\r\n";

class StopReactor : public std::exception
{
  public:
	const char* what() const noexcept override
	{
		return "stop test reactor";
	}
};

class StopHandler : public IEventHandler
{
  public:
	explicit StopHandler(int fd) : fd_(fd)
	{
	}

	int getFd() const
	{
		return fd_;
	}

	void handleReadEvent()
	{
		char byte;
		::read(fd_, &byte, 1);
		throw StopReactor();
	}

	void handleWriteEvent()
	{
	}

  private:
	int fd_;
};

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

TEST(ConnectionCgiIntegrationTest, RoutesCgiAsynchronouslyAndKeepsPipelineOrder)
{
	char directory[] = "/tmp/webserv_cgi_integration_XXXXXX";
	char* created = ::mkdtemp(directory);
	ASSERT_NE(nullptr, created);
	const std::string root(created);
	const std::string script_path = root + "/hello.sh";
	const std::string post_script_path = root + "/post.sh";
	const std::string redirect_script_path = root + "/redirect.sh";
	const std::string passthrough_script_path = root + "/passthrough.sh";
	const std::string failed_script_path = root + "/failed.sh";
	const std::string empty_script_path = root + "/empty.sh";
	const std::string static_path = root + "/after.txt";
	const std::string error_page_path = root + "/gateway.html";
	const std::string sub_dir = root + "/sub";
	const std::string cwd_script_path = sub_dir + "/cwd.sh";
	const std::string relative_data_path = sub_dir + "/relative.txt";
	ASSERT_EQ(0, ::mkdir(sub_dir.c_str(), 0700)) << std::strerror(errno);
	{
		std::ofstream script(script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script
			<< "#!/bin/sh\n"
			   "body=\"|${SCRIPT_FILENAME}|${QUERY_STRING}|${SERVER_PORT}\"\n"
			   "printf 'Status: 404 Not Found\\r\\n"
			   "Content-Type: text/plain\\r\\n\\r\\n%s' \"$body\"\n";
	}
	{
		std::ofstream script(post_script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script << "#!/bin/sh\n"
				  "body=$(cat)\n"
				  "printf 'Status: 200 OK\\r\\n"
				  "Content-Type: text/plain\\r\\n\\r\\n%s' \"$body\"\n";
	}
	{
		std::ofstream script(redirect_script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script << "#!/bin/sh\n"
				  "printf 'Status: 302 Found\\r\\n"
				  "Location: https://example.test/next\\r\\n\\r\\n'\n";
	}
	{
		std::ofstream script(passthrough_script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script << "#!/bin/sh\n"
				  "printf 'Status: 299 Raw Status\\r\\nx-RaW: "
				  "VaLuE\\r\\n\\r\\nraw!'\n";
	}
	{
		std::ofstream script(failed_script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script << "#!/bin/sh\nexit 1\n";
	}
	{
		std::ofstream script(empty_script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script << "#!/bin/sh\nexit 0\n";
	}
	{
		std::ofstream output(static_path.c_str());
		ASSERT_TRUE(output.is_open());
		output << "after CGI";
	}
	{
		std::ofstream output(error_page_path.c_str());
		ASSERT_TRUE(output.is_open());
		output << "gateway failure page";
	}
	{
		std::ofstream data(relative_data_path.c_str());
		ASSERT_TRUE(data.is_open());
		data << "relative-cwd-ok";
	}
	{
		std::ofstream script(cwd_script_path.c_str());
		ASSERT_TRUE(script.is_open());
		script << "#!/bin/sh\n"
				  "body=$(cat relative.txt)\n"
				  "printf 'Status: 200 OK\\r\\n"
				  "Content-Type: text/plain\\r\\n\\r\\n%s' \"$body\"\n";
	}

	PairFds pair;
	ASSERT_TRUE(pair.ok()) << std::strerror(errno);
	ASSERT_TRUE(setNonBlocking(pair.read_end())) << std::strerror(errno);
	ServerConfig config;
	config.ports_.clear();
	config.ports_.push_back(8080);
	LocationConfig location;
	location.path_ = "/";
	location.root_ = root;
	location.allowed_methods_.clear();
	location.allowed_methods_.push_back("GET");
	location.allowed_methods_.push_back("POST");
	location.cgi_extensions_[".sh"] = "/bin/sh";
	config.locations_.push_back(location);
	config.error_pages_[502] = error_page_path;

	Reactor reactor;
	Connection connection(pair.read_end(), config, reactor, 8080);
	reactor.registerHandler(&connection, READ);

	int wakeup[2] = {-1, -1};
	ASSERT_EQ(0, ::pipe(wakeup)) << std::strerror(errno);
	StopHandler stopper(wakeup[0]);
	reactor.registerHandler(&stopper, READ);
	std::thread loop(
		[&reactor]()
		{
			try
			{
				reactor.run();
			}
			catch (const StopReactor&)
			{
			}
		});

	const std::string requests =
		"GET /hello.sh?name=webserv HTTP/1.1\r\n"
		"Host: example.test:9000\r\n\r\n"
		"GET /after.txt HTTP/1.1\r\nHost: example.test:9000\r\n\r\n"
		"POST /post.sh HTTP/1.1\r\nHost: example.test:9000\r\n"
		"Content-Length: 9\r\n\r\npost-body"
		"GET /sub/cwd.sh HTTP/1.1\r\nHost: example.test:9000\r\n\r\n"
		"GET /redirect.sh HTTP/1.1\r\nHost: example.test:9000\r\n\r\n"
		"GET /passthrough.sh HTTP/1.1\r\nHost: example.test:9000\r\n\r\n"
		"GET /failed.sh HTTP/1.1\r\nHost: example.test:9000\r\n\r\n"
		"GET /empty.sh HTTP/1.1\r\nHost: example.test:9000\r\n\r\n";
	const bool request_written = writeAll(pair.client_end(), requests);
	std::string received;
	char buffer[4096];
	for (int waited = 0; request_written && waited < 5000; ++waited)
	{
		const ssize_t bytes =
			::recv(pair.client_end(), buffer, sizeof(buffer), MSG_DONTWAIT);
		if (bytes > 0)
		{
			received.append(buffer, static_cast<std::size_t>(bytes));
		}
		const std::size_t first_gateway = received.find("gateway failure page");
		if (first_gateway != std::string::npos &&
			received.find("gateway failure page", first_gateway + 1) !=
				std::string::npos)
		{
			break;
		}
		::usleep(1000);
	}
	const char wake = 'x';
	(void) ::write(wakeup[1], &wake, 1);
	loop.join();
	::close(wakeup[0]);
	::close(wakeup[1]);
	::unlink(script_path.c_str());
	::unlink(post_script_path.c_str());
	::unlink(redirect_script_path.c_str());
	::unlink(passthrough_script_path.c_str());
	::unlink(failed_script_path.c_str());
	::unlink(empty_script_path.c_str());
	::unlink(static_path.c_str());
	::unlink(error_page_path.c_str());
	::unlink(cwd_script_path.c_str());
	::unlink(relative_data_path.c_str());
	::rmdir(sub_dir.c_str());
	::rmdir(root.c_str());
	ASSERT_TRUE(request_written) << std::strerror(errno);

	const std::string cgi_body = "|" + script_path + "|name=webserv|9000";
	const std::size_t cgi_response = received.find("HTTP/1.1 404 Not Found");
	const std::size_t cgi_body_pos = received.find(cgi_body);
	const std::size_t static_response = received.find("HTTP/1.1 200 OK");
	const std::size_t static_body = received.find("after CGI");
	const std::size_t post_response =
		received.find("HTTP/1.1 200 OK", static_response + 1);
	const std::size_t post_body = received.find("post-body");
	const std::size_t cwd_response =
		received.find("HTTP/1.1 200 OK", post_response + 1);
	const std::size_t cwd_body = received.find("relative-cwd-ok");
	const std::size_t redirect_response = received.find("HTTP/1.1 302 Found");
	const std::size_t redirect_location =
		received.find("Location: https://example.test/next");
	const std::string raw_response =
		"HTTP/1.1 299 Raw Status\r\nContent-Length: 4\r\n"
		"Connection: keep-alive\r\n"
		"x-RaW: VaLuE\r\n\r\nraw!";
	const std::size_t raw_cgi_response = received.find(raw_response);
	const std::size_t first_gateway = received.find("HTTP/1.1 502 Bad Gateway");
	const std::size_t second_gateway = received.find(
		"HTTP/1.1 502 Bad Gateway",
		first_gateway == std::string::npos ? 0 : first_gateway + 1);
	const std::size_t first_gateway_body =
		received.find("gateway failure page", first_gateway);
	const std::size_t second_gateway_body =
		received.find("gateway failure page", second_gateway);
	EXPECT_NE(std::string::npos, cgi_response);
	EXPECT_NE(std::string::npos, cgi_body_pos);
	EXPECT_NE(std::string::npos, static_response);
	EXPECT_NE(std::string::npos, static_body);
	EXPECT_NE(std::string::npos, post_response);
	EXPECT_NE(std::string::npos, post_body);
	EXPECT_NE(std::string::npos, cwd_response);
	EXPECT_NE(std::string::npos, cwd_body);
	EXPECT_NE(std::string::npos, redirect_response);
	EXPECT_NE(std::string::npos, redirect_location);
	EXPECT_NE(std::string::npos, raw_cgi_response);
	EXPECT_NE(std::string::npos, first_gateway);
	EXPECT_NE(std::string::npos, second_gateway);
	EXPECT_NE(std::string::npos, first_gateway_body);
	EXPECT_NE(std::string::npos, second_gateway_body);
	EXPECT_LT(cgi_response, cgi_body_pos);
	EXPECT_LT(cgi_body_pos, static_response);
	EXPECT_LT(static_response, static_body);
	EXPECT_LT(static_body, post_response);
	EXPECT_LT(post_response, post_body);
	EXPECT_LT(post_body, cwd_response);
	EXPECT_LT(cwd_response, cwd_body);
	EXPECT_LT(cwd_body, redirect_response);
	EXPECT_LT(redirect_response, redirect_location);
	EXPECT_LT(redirect_location, raw_cgi_response);
	EXPECT_LT(raw_cgi_response, first_gateway);
	EXPECT_LT(first_gateway, first_gateway_body);
	EXPECT_LT(first_gateway_body, second_gateway);
	EXPECT_LT(second_gateway, second_gateway_body);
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

// Scenario: a request body arrives across several reads.
//   Given : a POST with a 20000 byte body split into three writes
//   When  : each write triggers one read event
//   Then  : the request completes only after the last chunk
TEST_F(ConnectionProcessRequestTest, BodySpreadAcrossReadsCompletesOnce)
{
	const std::string HEAD = "POST /submit HTTP/1.1\r\nHost: localhost\r\n"
							 "Content-Length: 20000\r\n\r\n";
	const std::string BODY(20000, 'a');

	deliver(HEAD + BODY.substr(0, 7000));
	EXPECT_EQ(nullptr, connection().getCurrentResponse());
	deliver(BODY.substr(7000, 7000));
	EXPECT_EQ(nullptr, connection().getCurrentResponse());
	deliver(BODY.substr(14000));

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(302, response->getStatusCode());
	EXPECT_TRUE(connection().getInBuffer().empty());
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

// Scenario: a HEAD request must not receive a body.
//   Given : a valid HEAD request
//   When  : the read event processes it
//   Then  : the headers describe the body and nothing follows the blank line
TEST_F(ConnectionProcessRequestTest, HeadResponseCarriesNoBody)
{
	deliver("HEAD / HTTP/1.1\r\nHost: localhost\r\n\r\n");

	const HttpResponse* response = connection().getCurrentResponse();
	ASSERT_NE(nullptr, response);
	EXPECT_EQ(405, response->getStatusCode());
	const std::string SERIALIZED = connection().getOutBuffer();
	EXPECT_NE(std::string::npos, SERIALIZED.find("\r\nContent-Length: "));
	EXPECT_EQ(std::string::npos, SERIALIZED.find("Content-Length: 0\r\n"));
	EXPECT_EQ(SERIALIZED.size(), SERIALIZED.find("\r\n\r\n") + 4);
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
