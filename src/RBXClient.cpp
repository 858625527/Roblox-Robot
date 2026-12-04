#include "RBXClient.h"
#include "LuaVM.h"
#include <slikenet/sleep.h>
#include <slikenet/peer.h>
#include <cctype>
#include <cstdlib>
#include <climits>
#include <chrono>
#include <thread>

namespace
{
bool ReadEndpoint(const Json::Value& value, SLNet::UdpEndpoint& endpoint)
{
	const Json::Value& address = value.isMember("Address") ?
		value["Address"] : value["address"];
	const Json::Value& port = value.isMember("Port") ?
		value["Port"] : value["port"];

	if (!address.isString() || !port.isUInt() || port.asUInt() == 0 ||
		port.asUInt() > 65535)
		return false;

	endpoint.host = address.asString();
	endpoint.port = static_cast<unsigned short>(port.asUInt());
	return !endpoint.host.empty();
}

bool FindRouteConfig(const Json::Value& value, Json::Value& result)
{
	if (value.isObject())
	{
		if (value.isMember("TokenValue") &&
			(value.isMember("MachineAddress") ||
			 value.isMember("ServerConnections")))
		{
			result = value;
			return true;
		}

		for (Json::ValueConstIterator it = value.begin(); it != value.end(); ++it)
			if (FindRouteConfig(*it, result))
				return true;
	}
	else if (value.isArray())
	{
		for (Json::ValueConstIterator it = value.begin(); it != value.end(); ++it)
			if (FindRouteConfig(*it, result))
				return true;
	}
	else if (value.isString())
	{
		Json::Value nested;
		Json::Reader reader;
		if (reader.parse(value.asString(), nested))
			return FindRouteConfig(nested, result);
	}

	return false;
}

bool FindStringField(const Json::Value& value, const char* name,
	std::string& result)
{
	if (value.isObject())
	{
		if (value.isMember(name) && value[name].isString())
		{
			result = value[name].asString();
			return true;
		}

		for (Json::ValueConstIterator it = value.begin(); it != value.end(); ++it)
			if (FindStringField(*it, name, result))
				return true;
	}
	else if (value.isArray())
	{
		for (Json::ValueConstIterator it = value.begin(); it != value.end(); ++it)
			if (FindStringField(*it, name, result))
				return true;
	}
	else if (value.isString())
	{
		Json::Value nested;
		Json::Reader reader;
		if (reader.parse(value.asString(), nested))
			return FindStringField(nested, name, result);
	}

	return false;
}

bool UrlDecode(const std::string& input, std::string& output)
{
	output.clear();
	output.reserve(input.size());
	for (std::size_t i = 0; i < input.size(); ++i)
	{
		if (input[i] != '%')
		{
			output.push_back(input[i]);
			continue;
		}
		if (i + 2 >= input.size() ||
			!std::isxdigit(static_cast<unsigned char>(input[i + 1])) ||
			!std::isxdigit(static_cast<unsigned char>(input[i + 2])))
			return false;
		const char hex[] = "0123456789abcdef";
		const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(input[i + 1])));
		const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(input[i + 2])));
		output.push_back(static_cast<char>((std::strchr(hex, a) - hex) * 16 +
			(std::strchr(hex, b) - hex)));
		i += 2;
	}
	return true;
}

bool ParseClientTicket(const std::string& ticket, SLNet::RobloxRoute& route)
{
	std::vector<std::string> parts;
	std::string part;
	for (std::size_t i = 0; i <= ticket.size(); ++i)
	{
		if (i == ticket.size() || ticket[i] == ';')
		{
			parts.push_back(part);
			part.clear();
		}
		else
			part.push_back(ticket[i]);
	}

	// Client::setTicket (0x1066f711a): StringView entries are 16 bytes.
	// +32/+48 select parts[2]/parts[3]; the last entry is the key selector.
	if (parts.size() < 5)
		return false;

	char* end = 0;
	const long type = std::strtol(parts.back().c_str(), &end, 10);
	if (end == parts.back().c_str() || *end != 0 || type < 0 || type > 255)
		return false;
	std::string first, second;
	std::vector<std::uint8_t> value;
	if (!UrlDecode(parts[2], first) || !Base64Cpp::decode(first, value) || value.empty())
		return false;
	route.early_auth_mac.assign(reinterpret_cast<const char*>(value.data()), value.size());
	if (!UrlDecode(parts[3], second) || !Base64Cpp::decode(second, value) || value.empty())
		return false;
	route.early_auth_payload.assign(reinterpret_cast<const char*>(value.data()), value.size());
	route.early_auth_type = static_cast<unsigned char>(type);
	return true;
}
}

RBXClient::RBXClient() {
	peer_ = nullptr;
	m_serverAddress = SLNet::UNASSIGNED_SYSTEM_ADDRESS;
	LuaVM::SetPacketSender([this](const char* data, std::size_t length, int priority, int reliability, int channel,
		bool joinData) {
		return SendPacket(data, length, priority, reliability, channel, joinData);
	});
	LuaVM::SetRakNetPacketSender([this](const char* data, std::size_t length) {
		return SendRakNetPacket(data, length);
	});
}

RBXClient::~RBXClient(){
	LuaVM::SetPacketSender(LuaVM::PacketSender());
	LuaVM::SetRakNetPacketSender(LuaVM::RakNetPacketSender());
	LuaVM::ClearJoinGameResponse();
	http_.Shutdown();
	if (peer_ == nullptr) {
		return;
	}

	peer_->Shutdown(300);
	SLNet::RakPeerInterface::DestroyInstance(peer_);
	peer_ = nullptr;
}

int RBXClient::Initialize(WebLaunchParams params)
{
	LuaVM::ClearJoinGameResponse();
	if (params.config_response.empty())
	{
		http_.Initialize(ssl_path_, gLogger, params.security_cookie);
		if (!http_.IsInitialized()) return 1;
	}
	launch_.reset(new WebLaunchFlow(
		[this](bool post, const std::string& url, const std::string& body,
			const std::vector<std::string>& headers, RBXBaseHttp::HttpCallback callback) {
			return post ? http_.PostAsync("", url, body, headers, callback) :
				http_.GetAsync("", url, headers, callback);
		}, gLogger, [this](const std::string& script) { Connect(script); }));
	launch_->Start(std::move(params));
	return launch_->Failed() || failed_ ? 1 : 0;
}

void RBXClient::Connect(const std::string& script)
{
	SLNet::RobloxRoute route;
	if (!BuildRobloxRoute(script, route)) { failed_ = true; return; }
	if (!LuaVM::SetJoinGameResponse(launch_->GetJoinGameResponseJson(), script))
	{
		failed_ = true;
		return;
	}
	peer_ = SLNet::RakPeerInterface::GetInstance();
	SLNet::SocketDescriptor socketDescriptor(0, 0);
	if (peer_->Startup(1, &socketDescriptor, 1) != SLNet::RAKNET_STARTED)
	{
		gLogger.FastLog(gNetworkLog, FLog::Error, "RakNet startup failed");
		failed_ = true;
		return;
	}
	gLogger.FastLogf(gNetworkLog, FLog::Info,
		"route: UDMUX %s:%u; RCC %s:%u; direct_server_return=%s",
		route.udmux_endpoint.host.c_str(), route.udmux_endpoint.port,
		route.rcc_endpoint.host.c_str(), route.rcc_endpoint.port,
		route.direct_server_return ? "true" : "false");
	static const char versionB[] = {0x37, 0x4F, 0x5E, 0x11, 0x6C, 0x45};
	const SLNet::ConnectionAttemptResult result = peer_->RBXConnect(route, versionB, sizeof(versionB));
	gLogger.FastLogf(gNetworkLog, FLog::Info, "RakNet connection attempt result=%d", static_cast<int>(result));
	if (result != SLNet::CONNECTION_ATTEMPT_STARTED) failed_ = true;
}

bool RBXClient::BuildRobloxRoute(const std::string& response,
	SLNet::RobloxRoute& route)
{
	Json::Value root;
	Json::Reader reader;
	if (!reader.parse(response, root, false))
	{
		gLogger.FastLog(gNetworkLog, FLog::Error,
			"join-game response is not valid JSON");
		return false;
	}

	Json::Value config;
	if (!FindRouteConfig(root, config))
	{
		gLogger.FastLog(gNetworkLog, FLog::Error,
			"join-game response has no usable route configuration");
		return false;
	}

	const Json::Value& connections = config["ServerConnections"];
	bool have_rcc = connections.isArray() && !connections.empty() &&
		ReadEndpoint(connections[0], route.rcc_endpoint);
	if (!have_rcc)
	{
		const Json::Value& address = config["MachineAddress"];
		const Json::Value& port = config["ServerPort"];
		Json::Value endpoint(Json::objectValue);
		endpoint["Address"] = address;
		endpoint["Port"] = port;
		have_rcc = ReadEndpoint(endpoint, route.rcc_endpoint);
	}
	if (!have_rcc)
	{
		gLogger.FastLog(gNetworkLog, FLog::Error,
			"join-game response has no valid RCC endpoint");
		return false;
	}

	const Json::Value& udmux = config["UdmuxEndpoints"];
	if (!(udmux.isArray() && !udmux.empty() &&
		ReadEndpoint(udmux[0], route.udmux_endpoint)))
		route.udmux_endpoint = route.rcc_endpoint;

	const Json::Value& token_value = config["TokenValue"];
	std::vector<std::uint8_t> token;
	if (!token_value.isString() ||
		!Base64Cpp::decode(token_value.asString(), token) || token.size() != 16)
	{
		gLogger.FastLog(gNetworkLog, FLog::Error,
			"join-game response has an invalid TokenValue");
		return false;
	}

	route.direct_server_return = config.get("DirectServerReturn", false).asBool();
	route.has_rupp_token = true;
	route.rupp_token.type = 1;
	std::memcpy(route.rupp_token.value, &token[0], token.size());

	std::string ephemeral_key;
	if (FindStringField(root, "EphemeralEarlyPubKey", ephemeral_key) &&
		!ephemeral_key.empty())
	{
		std::string decoded_url;
		std::vector<std::uint8_t> key;
		if (UrlDecode(ephemeral_key, decoded_url) &&
			Base64Cpp::decode(decoded_url, key) && key.size() == 32)
		{
			route.ephemeral_early_pub_key.assign(
				reinterpret_cast<const char*>(key.data()), key.size());
		}
		else
		{
			gLogger.FastLog(gNetworkLog, FLog::Error,
				"join-game response has an invalid EphemeralEarlyPubKey");
			return false;
		}
	}

	std::string client_ticket;
	if (FindStringField(root, "ClientTicket", client_ticket) &&
		!client_ticket.empty() && !ParseClientTicket(client_ticket, route))
	{
		gLogger.FastLog(gNetworkLog, FLog::Error,
			"join-game response has an invalid ClientTicket");
		return false;
	}

	return true;
}

bool RBXClient::SendPacket(const char* data, std::size_t length, int priority, int reliability, int channel,
	bool joinData)
{
	if (peer_ == nullptr || failed_ || data == nullptr || length == 0 ||
		priority < 0 || priority > 3 || reliability < 0 || reliability > 4 || channel < 0 || channel > 31 ||
		length > static_cast<std::size_t>(INT_MAX / 8) ||
		m_serverAddress == SLNet::UNASSIGNED_SYSTEM_ADDRESS ||
		peer_->GetConnectionState(m_serverAddress) != SLNet::IS_CONNECTED)
		return false;
	SLNet::RakPeer* rakPeer = static_cast<SLNet::RakPeer*>(peer_);
	const unsigned int packetId = static_cast<unsigned int>(static_cast<unsigned char>(data[0]));
	if (joinData)
	{
		const uint32_t result = rakPeer->SendJoinData(data, static_cast<int>(length), static_cast<PacketPriority>(priority),
			static_cast<PacketReliability>(reliability), static_cast<char>(channel), m_serverAddress, false) != 0;
		//gLogger.FastLogf(gNetworkLog, FLog::Debug,"Lua join packet queued: id=0x%02X bytes=%u priority=%d reliability=%d channel=%d result=%u",packetId, static_cast<unsigned int>(length), priority, reliability, channel,static_cast<unsigned int>(result));
		return result != 0;
	}
	const uint32_t result = peer_->Send(data, static_cast<int>(length), static_cast<PacketPriority>(priority),
		static_cast<PacketReliability>(reliability), static_cast<char>(channel), m_serverAddress, false) != 0;
	//gLogger.FastLogf(gNetworkLog, FLog::Debug,"Lua packet queued: id=0x%02X bytes=%u priority=%d reliability=%d channel=%d result=%u",packetId, static_cast<unsigned int>(length), priority, reliability, channel,static_cast<unsigned int>(result));
	return result != 0;
}

bool RBXClient::SendRakNetPacket(const char* data, std::size_t length)
{
	if (peer_ == nullptr || failed_ || data == nullptr || length == 0 ||
		length > static_cast<std::size_t>(INT_MAX) ||
		m_serverAddress == SLNet::UNASSIGNED_SYSTEM_ADDRESS ||
		peer_->GetConnectionState(m_serverAddress) != SLNet::IS_CONNECTED)
		return false;
	return static_cast<SLNet::RakPeer*>(peer_)->SendRakNetPacket(
		data, static_cast<int>(length), m_serverAddress);
}

int RBXClient::Run()
{
	for (;;)
	{
		const std::chrono::steady_clock::time_point frameStart = std::chrono::steady_clock::now();
		http_.Update();
		if (failed_ || !launch_ || launch_->Failed()) return 1;
		launch_->Update();
		if (failed_ || launch_->Failed()) return 1;
		// Bound each batch so a busy receive queue cannot starve frame callbacks.
		for (unsigned int packetCount = 0; packetCount < 256 && peer_ != nullptr; ++packetCount)
		{
			SLNet::Packet* packet = peer_->Receive();
			if (packet == nullptr)
				break;
			if (packet->length > 0)
			{
				const unsigned char id = packet->data[0];
				if (id == ID_CONNECTION_REQUEST_ACCEPTED)
				{
					m_serverAddress = packet->systemAddress;
					unsigned long long capabilities = 0;
					LuaVM::ClearServerCapabilities();
					if (peer_->GetRbxCapabilities(m_serverAddress, capabilities))
						LuaVM::SetServerCapabilities(capabilities);
					// RakNet has completed the reliable connection at this point. Run
					// the Lua connection hook before exposing the accepted packet to
					// the normal application packet callback.
					LuaVM::OnConnection();
					gLogger.FastLogf(gNetworkLog, FLog::Info, "ID_CONNECTION_REQUEST_ACCEPTED");
				}
				if (id == ID_CONNECTION_ATTEMPT_FAILED || id == ID_CONNECTION_LOST ||
					id == ID_DISCONNECTION_NOTIFICATION || id == ID_NO_FREE_INCOMING_CONNECTIONS ||
					id == ID_CONNECTION_BANNED || id == ID_INVALID_PASSWORD || id == ID_INCOMPATIBLE_PROTOCOL_VERSION)
				{
					gLogger.FastLogf(gNetworkLog, FLog::Error, "RakNet connection ended; packet ID=%u", id);
					failed_ = true;
					m_serverAddress = SLNet::UNASSIGNED_SYSTEM_ADDRESS;
					LuaVM::ClearServerCapabilities();
				}
				//for (unsigned int i = 0; i < packet->length; ++i)
				//	printf("%02x ", static_cast<unsigned char>(packet->data[i]));
				//printf("\n");
			}
			LuaVM::OnPacket(reinterpret_cast<const char*>(packet->data), packet->length);
			peer_->DeallocatePacket(packet);
			if (failed_) return 1;
		}
		LuaVM::OnFrame();
		std::this_thread::sleep_until(frameStart + std::chrono::milliseconds(16));
	}
}
