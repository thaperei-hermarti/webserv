/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   router_test.cpp                                    :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:25:38 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:25:39 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/Router.hpp"

#include "config/ServerConfig.hpp"
#include "http/request/HttpRequest.hpp"
#include "lexer/Lexer.hpp"
#include "parser/config/ConfigParser.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Scenario: the request URI does not match any configured location.
//   Given : a server with one location "/api"
//   When  : "/missing" is routed
//   Then  : the router returns 404 instead of dispatching to an arbitrary location
TEST(RouterTest, NoMatchingLocationReturnsNotFound)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/api";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/missing");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(404, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("<h1>404 Not Found</h1>"));
	EXPECT_NE(std::string::npos,
			  response.toString().find("/error_pages/404.jpg"));
}

// Scenario: a GET request matches a static location.
//   Given : location "/" rooted at "www"
//   When  : GET "/pages/about.html" is routed
//   Then  : the static file handler serves the page
TEST(RouterTest, GetDispatchesToStaticFileHandler)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/";
	location.root_ = "www";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/pages/about.html");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos, response.toString().find("Small static page"));
}

// Scenario: a location has a configured redirect.
//   Given : location "/go" returning 302 "/pages/about.html"
//   When  : GET "/go" is routed
//   Then  : the router returns the configured redirect
TEST(RouterTest, ConfiguredRedirectReturnsLocation)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/go";
	location.redirect_ = "302 /pages/about.html";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/go");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(302, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nLocation: /pages/about.html\r\n"));
}

// Scenario: a request uses a method the location does not allow.
//   Given : location "/assets" allowing only GET
//   When  : POST "/assets/style.css" is routed
//   Then  : the router returns 405 with an Allow header
TEST(RouterTest, DisallowedMethodReturns405AndAllowHeader)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/assets";
	location.root_ = "www";
	location.allowed_methods_.clear();
	location.allowed_methods_.push_back("GET");
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("POST");
	request.setUri("/assets/style.css");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(405, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nAllow: GET\r\n"));
	EXPECT_NE(std::string::npos,
			  response.toString().find("<h1>405 Method Not Allowed</h1>"));
}

// Scenario: the request uses a method the server does not implement.
//   Given : location "/assets" allowing GET
//   When  : a PUT or an invented method is routed
//   Then  : the router answers 501 Not Implemented
TEST(RouterTest, UnknownMethodReturns501)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/assets";
	location.root_ = "www";
	location.allowed_methods_.clear();
	location.allowed_methods_.push_back("GET");
	config.locations_.push_back(location);
	HttpRequest put;
	put.setMethod("PUT");
	put.setUri("/assets/style.css");
	HttpRequest invented;
	invented.setMethod("FOO");
	invented.setUri("/assets/style.css");

	HttpResponse response = router.route(put, config);
	EXPECT_EQ(501, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("HTTP/1.1 501 Not Implemented\r\n"));
	EXPECT_EQ(501, router.route(invented, config).getStatusCode());
}

// Scenario: a directory has no index and autoindex is disabled.
//   Given : location "/gallery" rooted at "www" with autoindex off
//   When  : GET "/gallery/" is routed
//   Then  : the router returns the 404 error page
TEST(RouterTest, AutoindexOffReturnsNotFoundErrorPage)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/gallery";
	location.root_ = "www/gallery";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/gallery/");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(404, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("<h1>404 Not Found</h1>"));
}

// Scenario: a location caps the request body below the server maximum.
//   Given : a location "/post_body" with a 100 byte limit
//   When  : a 101 byte POST is routed
//   Then  : the router answers 413 without dispatching the request
TEST(RouterTest, RejectsBodyOverLocationLimit)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/post_body";
	location.root_ = "www";
	location.client_max_body_size_ = 100;
	location.client_max_body_size_set_ = true;
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("POST");
	request.setUri("/post_body/note");
	request.setBody(std::string(101, 'a'));

	EXPECT_EQ(413, router.route(request, config).getStatusCode());
}

// Scenario: a location without its own limit inherits the server maximum.
//   Given : a server maximum of 100 bytes and a location without a limit
//   When  : a 101 byte POST is routed
//   Then  : the router answers 413
TEST(RouterTest, LocationWithoutLimitUsesServerLimit)
{
	Router router;
	ServerConfig config;
	config.client_max_body_size_ = 100;
	LocationConfig location;
	location.path_ = "/post_body";
	location.root_ = "www";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("POST");
	request.setUri("/post_body/note");
	request.setBody(std::string(101, 'a'));

	EXPECT_EQ(413, router.route(request, config).getStatusCode());
}

// Scenario: a directory listing is enabled for a location.
//   Given : location "/gallery" rooted at "www" with autoindex on
//   When  : GET "/gallery/" is routed
//   Then  : the generated listing is returned
TEST(RouterTest, AutoindexOnReturnsDirectoryListing)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/gallery";
	location.root_ = "www/gallery";
	location.autoindex_ = true;
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/gallery/");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("Index of /gallery/"));
	EXPECT_NE(std::string::npos,
			  response.toString().find("href=\"notes.txt\""));
}

// Scenario: a configured redirect cannot be parsed.
//   Given : a location with a malformed return directive
//   When  : GET is routed
//   Then  : the router returns an internal server error page
TEST(RouterTest, MalformedRedirectReturns500)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/broken";
	location.redirect_ = "302";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/broken");

	HttpResponse response = router.route(request, config);

	EXPECT_EQ(500, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("<h1>500 Internal Server Error</h1>"));
}

TEST(RouterTest, CgiDispatchFollowsMethodAndRedirectRules)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/cgi";
	location.allowed_methods_.clear();
	location.allowed_methods_.push_back("GET");
	location.cgi_extensions_[".py"] = "/usr/bin/python3";
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("GET");
	request.setUri("/cgi/hello.py?name=webserv");

	EXPECT_TRUE(router.isCgiRequest(request, config));

	request.setMethod("POST");
	EXPECT_FALSE(router.isCgiRequest(request, config));

	request.setMethod("GET");
	config.locations_[0].redirect_ = "302 /";
	EXPECT_FALSE(router.isCgiRequest(request, config));
}

// Scenario: the default configuration serves the fixture site.
//   Given : config/default.conf and the files under "www"
//   When  : the fixture routes are requested
//   Then  : pages, the listing, redirects, and errors resolve as configured
TEST(RouterTest, DefaultConfigServesFixtureSite)
{
	std::ifstream input("config/default.conf");
	ASSERT_TRUE(input.is_open());
	std::ostringstream contents;
	contents << input.rdbuf();
	Lexer lexer(contents.str());
	ConfigParser parser(lexer);
	std::vector<ServerConfig> servers = parser.parseConfig();
	ASSERT_EQ(1u, servers.size());

	Router router;
	ServerConfig& config = servers[0];
	HttpRequest request;
	request.setMethod("GET");

	request.setUri("/");
	HttpResponse response = router.route(request, config);
	EXPECT_EQ(200, response.getStatusCode());

	request.setUri("/pages/about.html");
	response = router.route(request, config);
	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos, response.toString().find("Small static page"));

	request.setUri("/assets/style.css");
	response = router.route(request, config);
	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nContent-Type: text/css\r\n"));

	request.setUri("/gallery");
	response = router.route(request, config);
	EXPECT_EQ(301, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nLocation: /gallery/\r\n"));

	request.setUri("/gallery/");
	response = router.route(request, config);
	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos, response.toString().find("cat.jpg"));

	request.setUri("/go");
	response = router.route(request, config);
	EXPECT_EQ(302, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nLocation: /pages/about.html\r\n"));

	request.setUri("/missing");
	response = router.route(request, config);
	EXPECT_EQ(404, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("<h1>404 Not Found</h1>"));

	request.setUri("/error_pages/404.jpg");
	response = router.route(request, config);
	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nContent-Type: image/jpeg\r\n"));
}

namespace
{
class RouterPostDeleteTest : public ::testing::Test
{
  protected:
	void SetUp() override
	{
		char pattern[] = "/tmp/webserv_router_XXXXXX";
		char* created = mkdtemp(pattern);
		ASSERT_NE(nullptr, created);
		store_ = created;
		location_.path_ = "/upload";
		location_.root_ = store_;
		location_.upload_store_ = store_;
		location_.upload_enabled_ = true;
		config_.locations_.push_back(location_);
	}

	void TearDown() override
	{
		std::filesystem::remove_all(store_);
	}

	void writeFile(const std::string& path, const std::string& body) const
	{
		std::ofstream output(path.c_str(), std::ios::binary);
		output << body;
	}

	std::string readFile(const std::string& path) const
	{
		std::ifstream input(path.c_str(), std::ios::binary);
		std::ostringstream contents;
		contents << input.rdbuf();
		return contents.str();
	}

	std::string store_;
	ServerConfig config_;
	LocationConfig location_;
};
} // namespace

// Scenario: a POST matches an upload-enabled location.
//   Given : location "/upload" with root and upload_store in one directory
//   When  : POST "/upload/note.txt" is routed
//   Then  : the upload handler stores the body and returns 201 Created
TEST_F(RouterPostDeleteTest, PostDispatchesToUploadHandler)
{
	Router router;
	HttpRequest request;
	request.setMethod("POST");
	request.setUri("/upload/note.txt");
	request.setBody("routed body");

	HttpResponse response = router.route(request, config_);

	EXPECT_EQ(201, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nLocation: /upload/note.txt\r\n"));
	EXPECT_EQ("routed body", readFile(store_ + "/note.txt"));
}

// Scenario: a DELETE matches a location rooted at the file's directory.
//   Given : location "/upload" and an existing "note.txt"
//   When  : DELETE "/upload/note.txt" is routed
//   Then  : the file is removed with 204 No Content
TEST_F(RouterPostDeleteTest, DeleteDispatchesToDeleteHandler)
{
	Router router;
	writeFile(store_ + "/note.txt", "bye");
	HttpRequest request;
	request.setMethod("DELETE");
	request.setUri("/upload/note.txt");

	HttpResponse response = router.route(request, config_);

	EXPECT_EQ(204, response.getStatusCode());
	EXPECT_FALSE(std::filesystem::exists(store_ + "/note.txt"));
}

// Scenario: the milestone 5 upload -> verify -> delete -> verify-gone cycle.
//   Given : location "/upload" with root and upload_store in one directory
//   When  : a file is POSTed, fetched, DELETEd, and fetched again
//   Then  : each step observes the resource's new state
TEST_F(RouterPostDeleteTest, UploadGetDeleteRoundTrip)
{
	Router router;
	HttpRequest request;
	request.setMethod("POST");
	request.setUri("/upload/cycle.txt");
	request.setBody("cycle body");

	HttpResponse response = router.route(request, config_);
	EXPECT_EQ(201, response.getStatusCode());

	request.setMethod("GET");
	request.setBody("");
	response = router.route(request, config_);
	EXPECT_EQ(200, response.getStatusCode());
	EXPECT_NE(std::string::npos, response.toString().find("cycle body"));

	request.setMethod("DELETE");
	response = router.route(request, config_);
	EXPECT_EQ(204, response.getStatusCode());
	EXPECT_FALSE(std::filesystem::exists(store_ + "/cycle.txt"));

	request.setMethod("GET");
	response = router.route(request, config_);
	EXPECT_EQ(404, response.getStatusCode());
}

// Scenario: a POST matches a location that allows POST but stores nothing.
//   Given : location "/form" without upload_dir
//   When  : POST "/form/note.txt" is routed
//   Then  : the router refuses the upload with 403
TEST_F(RouterPostDeleteTest, PostWithoutUploadStoreIsForbidden)
{
	Router router;
	ServerConfig config;
	LocationConfig location;
	location.path_ = "/form";
	location.root_ = store_;
	config.locations_.push_back(location);
	HttpRequest request;
	request.setMethod("POST");
	request.setUri("/form/note.txt");
	request.setBody("payload");

	EXPECT_EQ(403, router.route(request, config).getStatusCode());
}

// Scenario: a DELETE matches a directory instead of a file.
//   Given : location "/upload" and a subdirectory named "folder"
//   When  : DELETE "/upload/folder" is routed
//   Then  : the router refuses to remove the directory
TEST_F(RouterPostDeleteTest, DeleteDirectoryIsForbidden)
{
	Router router;
	std::filesystem::create_directory(store_ + "/folder");
	HttpRequest request;
	request.setMethod("DELETE");
	request.setUri("/upload/folder");

	EXPECT_EQ(403, router.route(request, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_directory(store_ + "/folder"));
}
