<<<<<<< HEAD
/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   upload_handler_test.cpp                            :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:26:03 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:26:03 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/UploadHandler.hpp"

#include <gtest/gtest.h>

TEST(UploadHandlerTest, HeaderCompiles)
{
	SUCCEED();
}
||||||| 72d8e3f
=======
/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   upload_handler_test.cpp                            :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:26:03 by hermarti          #+#    #+#             */
/*   Updated: 2026/11/30 21:30:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/UploadHandler.hpp"

#include "config/LocationConfig.hpp"
#include "http/request/HttpRequest.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

namespace
{
class UploadHandlerTest : public ::testing::Test
{
  protected:
	void SetUp() override
	{
		char pattern[] = "/tmp/webserv_upload_XXXXXX";
		char* created = mkdtemp(pattern);
		ASSERT_NE(nullptr, created);
		store_ = created;
		config_.path_ = "/upload";
		config_.root_ = store_;
		config_.upload_store_ = store_;
		config_.upload_enabled_ = true;
	}

	void TearDown() override
	{
		std::filesystem::remove_all(store_);
	}

	std::string readFile(const std::string& path) const
	{
		std::ifstream input(path.c_str(), std::ios::binary);
		std::ostringstream contents;
		contents << input.rdbuf();
		return contents.str();
	}

	std::string store_;
	LocationConfig config_;
};

HttpRequest postRequest(const std::string& uri, const std::string& body)
{
	HttpRequest request;
	request.setMethod("POST");
	request.setUri(uri);
	request.setBody(body);
	return request;
}
} // namespace

// Scenario: a POST names a file below an upload-enabled location.
//   Given : location "/upload" storing into a writable directory
//   When  : POST "/upload/note.txt" carries a body
//   Then  : the body is written and 201 Created points at the new resource
TEST_F(UploadHandlerTest, StoresUploadedBody)
{
	UploadHandler handler;
	HttpRequest request = postRequest("/upload/note.txt", "hello upload");

	HttpResponse response = handler.handle(request, config_);

	EXPECT_EQ(201, response.getStatusCode());
	EXPECT_NE(std::string::npos,
			  response.toString().find("\r\nLocation: /upload/note.txt\r\n"));
	EXPECT_EQ("hello upload", readFile(store_ + "/note.txt"));
}

// Scenario: the uploaded body contains bytes that are not printable.
//   Given : location "/upload" storing into a writable directory
//   When  : POST "/upload/data.bin" carries binary content
//   Then  : every byte is preserved
TEST_F(UploadHandlerTest, PreservesBinaryBody)
{
	UploadHandler handler;
	const std::string BODY("a\0b\1c", 5);
	HttpRequest request = postRequest("/upload/data.bin", BODY);

	HttpResponse response = handler.handle(request, config_);

	EXPECT_EQ(201, response.getStatusCode());
	EXPECT_EQ(BODY, readFile(store_ + "/data.bin"));
}

// Scenario: the supplied name tries to climb out of the upload directory.
//   Given : location "/upload" storing into a writable directory
//   When  : POST "/upload/../evil.txt" is handled
//   Then  : the request is rejected and nothing is written
TEST_F(UploadHandlerTest, RejectsParentTraversal)
{
	UploadHandler handler;
	HttpRequest request = postRequest("/upload/../evil.txt", "payload");

	EXPECT_EQ(400, handler.handle(request, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_empty(store_));
}

// Scenario: the supplied name looks like an absolute path.
//   Given : location "/upload" storing into a writable directory
//   When  : POST "/upload//etc/passwd" is handled
//   Then  : the name is rejected as unsafe
TEST_F(UploadHandlerTest, RejectsAbsolutePath)
{
	UploadHandler handler;
	HttpRequest request = postRequest("/upload//etc/passwd", "payload");

	EXPECT_EQ(400, handler.handle(request, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_empty(store_));
}

// Scenario: the supplied name contains more than one path segment.
//   Given : location "/upload" storing into a writable directory
//   When  : POST "/upload/sub/note.txt" is handled
//   Then  : the nested name is rejected instead of creating directories
TEST_F(UploadHandlerTest, RejectsNestedName)
{
	UploadHandler handler;
	HttpRequest request = postRequest("/upload/sub/note.txt", "payload");

	EXPECT_EQ(400, handler.handle(request, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_empty(store_));
}

// Scenario: the request does not supply a filename at all.
//   Given : location "/upload" storing into a writable directory
//   When  : POST targets the location root, with and without a slash
//   Then  : both requests are rejected as bad input
TEST_F(UploadHandlerTest, RejectsMissingFilename)
{
	UploadHandler handler;
	HttpRequest with_slash = postRequest("/upload/", "payload");
	HttpRequest without_slash = postRequest("/upload", "payload");

	EXPECT_EQ(400, handler.handle(with_slash, config_).getStatusCode());
	EXPECT_EQ(400, handler.handle(without_slash, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_empty(store_));
}

// Scenario: the filename hides a traversal behind percent encoding.
//   Given : location "/upload" storing into a writable directory
//   When  : POST "/upload/%2e%2e%2fevil.txt" is handled
//   Then  : the encoded name is rejected
TEST_F(UploadHandlerTest, RejectsPercentEncodedName)
{
	UploadHandler handler;
	HttpRequest request = postRequest("/upload/%2e%2e%2fevil.txt", "payload");

	EXPECT_EQ(400, handler.handle(request, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_empty(store_));
}

// Scenario: the location allows POST but has no upload store configured.
//   Given : location "/upload" without upload_dir
//   When  : POST "/upload/note.txt" is handled
//   Then  : the handler refuses the upload
TEST_F(UploadHandlerTest, ForbiddenWithoutUploadStore)
{
	UploadHandler handler;
	config_.upload_enabled_ = false;
	config_.upload_store_.clear();
	HttpRequest request = postRequest("/upload/note.txt", "payload");

	EXPECT_EQ(403, handler.handle(request, config_).getStatusCode());
}

// Scenario: the configured upload store does not exist.
//   Given : location "/upload" pointing at a missing directory
//   When  : POST "/upload/note.txt" is handled
//   Then  : the server reports a configuration failure
TEST_F(UploadHandlerTest, ServerErrorWhenStoreMissing)
{
	UploadHandler handler;
	config_.upload_store_ = store_ + "/missing";
	HttpRequest request = postRequest("/upload/note.txt", "payload");

	EXPECT_EQ(500, handler.handle(request, config_).getStatusCode());
}

// Scenario: the supplied name matches an existing directory.
//   Given : location "/upload" and a directory named "folder" in the store
//   When  : POST "/upload/folder" is handled
//   Then  : the handler refuses to replace the directory with a file
TEST_F(UploadHandlerTest, RejectsDirectoryTarget)
{
	UploadHandler handler;
	std::filesystem::create_directory(store_ + "/folder");
	HttpRequest request = postRequest("/upload/folder", "payload");

	EXPECT_EQ(403, handler.handle(request, config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_directory(store_ + "/folder"));
}
>>>>>>> dev
