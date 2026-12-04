<<<<<<< HEAD
/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   delete_handler_test.cpp                            :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:25:16 by hermarti          #+#    #+#             */
/*   Updated: 2026/08/14 13:25:16 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/DeleteHandler.hpp"

#include <gtest/gtest.h>

TEST(DeleteHandlerTest, HeaderCompiles)
{
	SUCCEED();
}
||||||| 72d8e3f
=======
/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   delete_handler_test.cpp                            :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: hermarti <hermarti@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/08/14 13:25:16 by hermarti          #+#    #+#             */
/*   Updated: 2026/11/30 21:30:00 by hermarti         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "server/DeleteHandler.hpp"

#include "config/LocationConfig.hpp"
#include "http/request/HttpRequest.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>

namespace
{
class DeleteHandlerTest : public ::testing::Test
{
  protected:
	void SetUp() override
	{
		char pattern[] = "/tmp/webserv_delete_XXXXXX";
		char* created = mkdtemp(pattern);
		ASSERT_NE(nullptr, created);
		store_ = created;
		config_.path_ = "/upload";
		config_.root_ = store_;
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

	std::string store_;
	LocationConfig config_;
};

HttpResponse deleteRequest(DeleteHandler& handler,
						   const std::string& uri,
						   LocationConfig& config)
{
	HttpRequest request;
	request.setMethod("DELETE");
	request.setUri(uri);
	return handler.handle(request, config);
}
} // namespace

// Scenario: DELETE targets an existing file below the location root.
//   Given : location "/upload" rooted at a directory with "note.txt"
//   When  : DELETE "/upload/note.txt" is handled
//   Then  : the file is removed and the response is 204 No Content
TEST_F(DeleteHandlerTest, RemovesFileAndReturnsNoContent)
{
	DeleteHandler handler;
	writeFile(store_ + "/note.txt", "bye");

	HttpResponse response = deleteRequest(handler, "/upload/note.txt", config_);

	EXPECT_EQ(204, response.getStatusCode());
	EXPECT_FALSE(std::filesystem::exists(store_ + "/note.txt"));
	EXPECT_EQ(std::string::npos, response.toString().find("Content-Length"));
}

// Scenario: DELETE targets a file that does not exist.
//   Given : location "/upload" rooted at an empty directory
//   When  : DELETE "/upload/missing.txt" is handled
//   Then  : the handler reports 404
TEST_F(DeleteHandlerTest, MissingFileReturnsNotFound)
{
	DeleteHandler handler;

	EXPECT_EQ(
		404,
		deleteRequest(handler, "/upload/missing.txt", config_).getStatusCode());
}

// Scenario: DELETE targets a directory.
//   Given : location "/upload" rooted at a directory with a subdirectory
//   When  : DELETE "/upload/folder" is handled
//   Then  : the handler refuses to remove directories
TEST_F(DeleteHandlerTest, DirectoryReturnsForbidden)
{
	DeleteHandler handler;
	std::filesystem::create_directory(store_ + "/folder");

	EXPECT_EQ(
		403, deleteRequest(handler, "/upload/folder", config_).getStatusCode());
	EXPECT_TRUE(std::filesystem::is_directory(store_ + "/folder"));
}

// Scenario: the URI tries to climb out of the location root.
//   Given : location "/upload" rooted at a directory
//   When  : DELETE "/upload/../outside.txt" is handled
//   Then  : the path is rejected as bad input
TEST_F(DeleteHandlerTest, RejectsParentTraversal)
{
	DeleteHandler handler;

	EXPECT_EQ(400,
			  deleteRequest(handler, "/upload/../outside.txt", config_)
				  .getStatusCode());
}

// Scenario: the location has no root configured.
//   Given : location "/upload" without a root
//   When  : DELETE "/upload/note.txt" is handled
//   Then  : the path cannot be resolved and the request is rejected
TEST_F(DeleteHandlerTest, MissingRootReturnsBadRequest)
{
	DeleteHandler handler;
	config_.root_.clear();

	EXPECT_EQ(
		400,
		deleteRequest(handler, "/upload/note.txt", config_).getStatusCode());
}

// Scenario: the parent directory forbids removing its entries.
//   Given : a file inside a directory that is not writable
//   When  : DELETE targets that file
//   Then  : the handler reports 403 and keeps the file
TEST_F(DeleteHandlerTest, DeniedWhenParentNotWritable)
{
	if (geteuid() == 0)
	{
		GTEST_SKIP() << "root bypasses directory permissions";
	}
	DeleteHandler handler;
	std::filesystem::create_directory(store_ + "/locked");
	writeFile(store_ + "/locked/note.txt", "bye");
	ASSERT_EQ(0, chmod((store_ + "/locked").c_str(), 0500));

	EXPECT_EQ(403,
			  deleteRequest(handler, "/upload/locked/note.txt", config_)
				  .getStatusCode());
	EXPECT_TRUE(std::filesystem::exists(store_ + "/locked/note.txt"));
	chmod((store_ + "/locked").c_str(), 0700);
}
>>>>>>> dev
