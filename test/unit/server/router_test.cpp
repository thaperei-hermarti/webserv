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

// Scenario: a directory has no index and autoindex is disabled.
//   Given : location "/gallery" rooted at "www" with autoindex off
//   When  : GET "/gallery/" is routed
//   Then  : the router returns the 403 error page
TEST(RouterTest, AutoindexOffReturnsForbiddenErrorPage)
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

	EXPECT_EQ(403, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("<h1>403 Forbidden</h1>"));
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
