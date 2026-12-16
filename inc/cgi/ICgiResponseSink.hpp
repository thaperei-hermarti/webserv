/* ************************************************************************** */
/*                                                                            */
/*                                                        :::      ::::::::   */
/*   ICgiResponseSink.hpp                               :+:      :+:    :+:   */
/*                                                    +:+ +:+         +:+     */
/*   By: thaperei <thaperei@student.42sp.org.br>    +#+  +:+       +#+        */
/*                                                +#+#+#+#+#+   +#+           */
/*   Created: 2026/12/14 07:22:15 by thaperei          #+#    #+#             */
/*   Updated: 2026/12/14 07:22:16 by thaperei         ###   ########.fr       */
/*                                                                            */
/* ************************************************************************** */

#ifndef WEBSERV_CGI_ICGIRESPONSESINK_HPP
#define WEBSERV_CGI_ICGIRESPONSESINK_HPP

#include <string>

class CgiHandler;

class ICgiResponseSink
{
  public:
	virtual ~ICgiResponseSink();
	virtual void onCgiComplete(CgiHandler* handler,
							   const std::string& output,
							   bool gateway_error) = 0;
};

#endif
