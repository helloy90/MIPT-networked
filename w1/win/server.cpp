#include "Server.h"

#include "ConnectionCheckMsg.h"
#include "DisplayLog.h"



static const std::unordered_map<std::string, Server::RequestType> simpleRequests = {
	{"/___autoconnect", Server::RequestType::Connect},
	{"/duel", Server::RequestType::DuelStart},
	{ConnectionCheck::checkAnswerMsg, Server::RequestType::ConnectionCheck},
	{"/quit", Server::RequestType::Disconnect},
};

static const std::unordered_map<std::string, Server::RequestType> compositeRequests = {
	{"/all ", Server::RequestType::Broadcast},
	{"/w ", Server::RequestType::DirectMessage},
	{"/answer ", Server::RequestType::DuelAnswer},
};

static const Server::TimeDuration timeBeforeDisconnect = Server::TimeDuration(5);
static const Server::TimeDuration timeBetweenChecks = Server::TimeDuration(1);
static Server::TimePoint lastGlobalCheck;

static __forceinline std::string cutFirstWordStr(const std::string& string)
{
	std::string::size_type index = string.find_first_of(" \t");
	return (index != std::string::npos) ? string.substr(index + 1) : "";
}

Server::Server()
	: fd(-1)
	, valid(false)
{
	Logger::get().init(Logger::InitInfo{
		.useCout = true,
		.useOstream = true,
	});

	wsa = std::make_unique<WSA>();
	if (!wsa->is_initialized())
	{
		Logger::get().log(LogType::Error, "Failed to initialize WSA\n");
		return;
	}

	const char* PORT = "2026";

	fd = create_server(PORT);
	if (fd == -1)
	{
		Logger::get().log(LogType::Error, "Failed to create a socket\n");
		return;
	}

	Logger::get().log(LogType::None, "ChatServer - Listening!\n");

	valid = true;
}

void Server::run()
{
	fd_set readSet;
	FD_ZERO(&readSet);
	timeval timeout = {0, 100000}; // 100 ms

	lastGlobalCheck = Clock::now();
	while (true)
	{
		FD_SET(fd, &readSet);
		select((int)fd + 1, &readSet, NULL, NULL, &timeout);

		if (FD_ISSET((SOCKET)fd, &readSet))
		{
			constexpr size_t bufferSize = 1000;
			static char buffer[bufferSize];
			memset(buffer, 0, bufferSize);

			sockaddr_in socketInfo;
			int socketLen = sizeof(sockaddr_in);
			int num_bytes = recvfrom((SOCKET)fd, buffer, bufferSize - 1, 0, (sockaddr*)&socketInfo, &socketLen);

			if (num_bytes > 0)
			{
				auto now = Clock::now();
				ClientInfo client = {
					.socketInfo = socketInfo,
					.ip = inet_ntoa(socketInfo.sin_addr),
					.port = ntohs(socketInfo.sin_port),
					.lastCheck = now,
				};

				std::string requestBuffer = buffer;
				processRequest(client, requestBuffer);
			}
		}

		sendConnectionChecks();
		checkConnections();
	}
}

void Server::processRequest(const ClientInfo& client, const std::string& request_buffer)
{
	Server::RequestType type = getRequestTypeFromBuffer(request_buffer);
	std::string truncatedMessage = "";
	std::string port = "";

	switch (type)
	{
		case RequestType::Connect:
			if (!clientInfos.contains(client.port))
			{
				Logger::get().log(LogType::Info, "Client with address ", client.getAddress(), " connected.");
			}
			clientInfos[client.port] = client;
			break;
		case RequestType::Broadcast:
			broadcastMessage(cutFirstWordStr(request_buffer), client.port);
			break;
		case RequestType::DirectMessage:
			truncatedMessage = cutFirstWordStr(request_buffer);
			port = truncatedMessage.substr(0, truncatedMessage.find_first_of(" \t"));
			sendDirectMessage(cutFirstWordStr(truncatedMessage), port, client.port);
			break;
		case RequestType::DuelStart:
			processDuelStart(client.port);
			break;
		case RequestType::DuelAnswer:
			truncatedMessage = cutFirstWordStr(request_buffer);
			processDuelAnswer(client.port, truncatedMessage.substr(0, truncatedMessage.find_first_of(" \t")));
			break;
		case RequestType::ConnectionCheck:
			clientInfos[client.port].lastCheck = Clock::now();
			break;
		case RequestType::Disconnect:
			Logger::get().log(LogType::Info, clientInfos[client.port].getAddress(), " has disconnected.");
			disconnectClient(client.port);
			break;
		case RequestType::None:
		default:
			Logger::get().log(LogType::None, "<", clientInfos[client.port].getAddress(), "> ", request_buffer);
			break;
	}
}

Server::RequestType Server::getRequestTypeFromBuffer(const std::string& request_buffer)
{
	for (const auto& [prefix, type] : simpleRequests)
	{
		if (request_buffer == prefix)
		{
			return type;
		}
	}

	for (const auto& [prefix, type] : compositeRequests)
	{
		if (request_buffer.starts_with(prefix))
		{
			return type;
		}
	}
	if (request_buffer.starts_with('/'))
	{
		Logger::get().log(LogType::Warning, "Unknown command encountered. Treating it as regular message.");
	}
	return RequestType::None;
}

void Server::sendConnectionChecks()
{
	const auto now = Clock::now();
	if (now - lastGlobalCheck < timeBetweenChecks)
	{
		return;
	}

	for (const auto& [port, client] : clientInfos)
	{
		sendToSocket(ConnectionCheck::checkMsg, client.socketInfo);
	}

	lastGlobalCheck = now;
}

void Server::checkConnections()
{
	const auto now = Clock::now();
	std::vector<uint32_t> portsTodisconnect;

	for (const auto& [port, client] : clientInfos)
	{
		if (now - client.lastCheck > timeBeforeDisconnect)
		{
			Logger::get().log(LogType::Info, client.getAddress(), " has disconnected (timeout).");

			portsTodisconnect.emplace_back(port);
		}
	}

	for (const uint32_t port : portsTodisconnect)
	{
		disconnectClient(port);
	}
}

void Server::broadcastMessage(const std::string& message, uint32_t exclude_port)
{
	for (const auto& [port, client] : clientInfos)
	{
		if (port != exclude_port)
		{
			sendToSocket(message, client.socketInfo);
		}
	}
}

void Server::sendDirectMessage(const std::string& message, const std::string& receiver_port, uint32_t exclude_port)
{
	uint32_t port = parsePort(receiver_port);

	if (port == 0)
	{
		return;
	}

	if (port == exclude_port)
	{
		Logger::get().log(LogType::Warning, "Sending message to self is prohibited, so no action will be taken.");
		return;
	}

	if (!clientInfos.contains(port))
	{
		static const std::string errorString = "No user is connected to this port.";
		sendToSocket(errorString, clientInfos[exclude_port].socketInfo);
		return;
	}

	sendToSocket(message, clientInfos[port].socketInfo);
}

void Server::sendToSocket(const std::string& message, const sockaddr_in& address_info)
{
	sendto((SOCKET)fd, message.c_str(), static_cast<int>(message.size()), 0, (sockaddr*)&address_info,
		sizeof(address_info));
}

void Server::disconnectClient(uint32_t client_port)
{
	duelsExtension.terminateDuel(client_port, false);
	clientInfos.erase(client_port);
}

void Server::processDuelStart(uint32_t client_port)
{
	auto [equation, firstPlayerPort, secondPlayerPort] = duelsExtension.initiateDuel(client_port);
	if (equation != "")
	{
		sendToSocket(equation, clientInfos[firstPlayerPort].socketInfo);
		sendToSocket(equation, clientInfos[secondPlayerPort].socketInfo);
	}
}

void Server::processDuelAnswer(uint32_t client_port, const std::string& client_answer)
{
	int32_t answer = 0;
	try
	{
		answer = std::stoi(client_answer);
	}
	catch (...)
	{
		Logger::get().log(
			LogType::Error, "Invalid answer message in duel from ", clientInfos[client_port].getAddress(), ".");
		return;
	}

	if (std::to_string(answer).size() != client_answer.size())
	{
		Logger::get().log(LogType::Error, "Answer from ", clientInfos[client_port].getAddress(),
			" contains incorrect characters, only digits are possible.");
		return;
	}

	if (duelsExtension.isAnswerCorrect(client_port, answer))
	{
		static const std::string winnerMsg = std::to_string(client_port) + " is the winner!";
		broadcastMessage(winnerMsg, 0);
	}
}

uint32_t Server::parsePort(const std::string& receiver_port)
{
	uint32_t port = 0;
	try
	{
		port = std::stoul(receiver_port);
	}
	catch (...)
	{
		Logger::get().log(LogType::Error, "Invalid port in direct message.");
		return 0;
	}

	if (port == 0 || port > 65536)
	{
		Logger::get().log(LogType::Error, "Port is out of possible range.");
		return 0;
	}

	if (std::to_string(port).size() != receiver_port.size())
	{
		Logger::get().log(LogType::Error, "Port contains incorrect characters, only digits are possible.");
		return 0;
	}

	return port;
}