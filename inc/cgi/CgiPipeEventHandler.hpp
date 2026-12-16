/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   CgiPipeEventHandler.hpp                            :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: thaperei <thaperei@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/12/14 07:22:18 by thaperei          #+#    #+#             */
/*   Updated: 2026/12/14 07:22:19 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_CGI_CGIPIPEEVENTHANDLER_HPP
#define WEBSERV_CGI_CGIPIPEEVENTHANDLER_HPP

#include "server/IEventHandler.hpp"

class CgiHandler;

class CgiPipeEventHandler : public IEventHandler
{
  public:
	CgiPipeEventHandler(CgiHandler& owner, int fd, bool input);

	int getFd() const;
	void handleReadEvent();
	void handleWriteEvent();

  private:
	CgiHandler& owner_;
	int fd_;
	bool input_;
};

#endif
