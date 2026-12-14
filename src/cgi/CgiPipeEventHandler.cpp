/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   CgiPipeEventHandler.cpp                            :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: thaperei <thaperei@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/12/14 07:21:41 by thaperei          #+#    #+#             */
/*   Updated: 2026/12/14 07:21:42 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#include "cgi/CgiPipeEventHandler.hpp"

#include "cgi/CgiHandler.hpp"

CgiPipeEventHandler::CgiPipeEventHandler(CgiHandler& owner, int fd, bool input)
	: owner_(owner), fd_(fd), input_(input)
{
}

int CgiPipeEventHandler::getFd() const
{
	return fd_;
}

void CgiPipeEventHandler::handleReadEvent()
{
	if (input_)
	{
		owner_.closeInput();
	}
	else
	{
		owner_.readChildOutput();
	}
}

void CgiPipeEventHandler::handleWriteEvent()
{
	if (input_)
	{
		owner_.writeChildInput();
	}
}
