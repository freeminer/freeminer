/*
Copyright (C) 2026 proller <proler@gmail.com>
*/

/*
This file is part of Freeminer.

Freeminer is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Freeminer  is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Freeminer.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "client.h"
#include "itemdef.h"
#include "client/inputhandler.h"

#include "config.h"
#if USE_CLIENT_MCP

#include <boost/asio/ip/address.hpp>
#include <boost/asio/post.hpp>
#include <websocketpp/http/constants.hpp>

#include "chat.h"
#include "chatmessage.h"
#include "client/localplayer.h"
#include "client/clientobject.h"
#include "client/content_cao.h"
#include "client/renderingengine.h"
#include "clientmap.h"
#include "constants.h"
#include "inventory.h"
#include "inventorymanager.h"
#include "irr_v3d.h"
#include "log.h"
#include "mapblock.h"
#include "mapnode.h"
#include "nodedef.h"
#include "settings.h"
#include "util/numeric.h"
#include "util/pointedthing.h"
#include "util/screenshot.h"
#include "version.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <unordered_map>

void Client::startMCPStreamableHttpServer(int port)
{
#if USE_CLIENT_MCP
	if (m_http_server_running)
		return;

	try {
		m_mcp_http_server.init_asio();
		m_mcp_http_server.set_reuse_addr(true);
		m_mcp_http_server.clear_access_channels(websocketpp::log::alevel::all);
		m_mcp_http_server.set_http_handler([this](websocketpp::connection_hdl hdl) {
			this->onMCPStreamableHttp(hdl);
		});

		websocketpp::lib::error_code ec;
		websocketpp::lib::asio::ip::tcp::endpoint endpoint(
				boost::asio::ip::make_address("127.0.0.1"), port);
		m_mcp_http_server.listen(endpoint, ec);
		if (ec) {
			errorstream << "Failed to bind MCP Streamable HTTP server to port " << port
						<< ": " << ec.message() << std::endl;
			return;
		}
		m_mcp_http_server.start_accept(ec);
		if (ec) {
			errorstream << "Failed to start MCP Streamable HTTP accept loop: "
						<< ec.message() << std::endl;
			return;
		}

		m_http_server_running = true;
		m_http_server_thread = std::thread([this]() {
			try {
				m_mcp_http_server.run();
			} catch (const std::exception &e) {
				errorstream << "MCP Streamable HTTP server error: " << e.what()
							<< std::endl;
			}
		});
		actionstream << "MCP Streamable HTTP transport started on http://127.0.0.1:"
					 << port << "/mcp" << std::endl;
	} catch (const std::exception &e) {
		errorstream << "Failed to start MCP Streamable HTTP server: " << e.what()
					<< std::endl;
	}
#endif
}

void Client::stopMCPServer()
{
#if USE_CLIENT_MCP
	if (m_http_server_running) {
		m_http_server_running = false;
		m_mcp_http_server.stop_listening();
		m_mcp_http_server.stop();
		if (m_http_server_thread.joinable())
			m_http_server_thread.join();
		m_mcp_http_sessions.clear();
		infostream << "MCP Streamable HTTP server stopped" << std::endl;
	}
	std::lock_guard<std::mutex> lock(m_mcp_request_mutex);
	m_mcp_requests.clear();
#endif
}

#endif
