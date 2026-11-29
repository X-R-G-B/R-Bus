/*
** EPITECH PROJECT, 2023
** r-type
** File description:
** NitworkMainServer
*/

#ifdef _WIN32
    #include <sstream>
    #include <tchar.h>
#else
extern "C"
{
    #include <unistd.h>
}
#endif
#include "B-luga/Logger.hpp"
#include "NitworkMainServer.hpp"
#include "ResourcesManager.hpp"

namespace Nitwork {
    // NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables)
    NitworkMainServer NitworkMainServer::_instance = NitworkMainServer();
    // NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables)
    NitworkMainServer &NitworkMainServer::getInstance()
    {
        return _instance;
    }

    bool NitworkMainServer::startServer(int port, int nbPlayer, int threadNb, int tick)
    {
        _maxNbPlayer = nbPlayer;
        return ANitwork::start(port, threadNb, tick);
    }

    void NitworkMainServer::stop()
    {
#ifdef _WIN32
        for (auto pid : _lobbyPids) {
            HANDLE hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
            if (hProcess != NULL) {
                TerminateProcess(hProcess, 0);
                CloseHandle(hProcess);
            }
        }
#else
        for (auto pid : _lobbyPids) {
            kill(pid, SIGINT);
        }
#endif
        ANitwork::stop();
    }

    /* Handlers methods of the received actions */
    void NitworkMainServer::sendConnectMainServerResp(const boost::asio::ip::udp::endpoint &endpoint)
    {
        struct packetConnectMainServerResp_s packetConnectMainServerResp = {
            .header =
                {.magick1          = HEADER_CODE1,
                         .ids_received     = 0,
                         .last_id_received = 0,
                         .id               = 0,
                         .nb_action        = 1,
                         .magick2          = HEADER_CODE2},
            .action = {.magick = NITWORK_CONNECT_MAIN_SERVER_RESP},
            .msg    = {.magick = MAGICK_CONNECT_MAIN_SERVER_RESP}
        };

        Packet packet(
            packetConnectMainServerResp.action.magick,
            std::make_any<struct packetConnectMainServerResp_s>(packetConnectMainServerResp),
            endpoint);
        addPacketToSend(packet);
    }

    void NitworkMainServer::handleInitMsg(std::any & /* unused */, boost::asio::ip::udp::endpoint &endpoint)
    {
        if (isClientAlreadyConnected(endpoint)) {
            Logger::warn("Client already connected");
            sendConnectMainServerResp(endpoint);
            return;
        }
        _endpoints.emplace_back(endpoint);
        sendConnectMainServerResp(endpoint);
    }

    /* End of handlers methods of the received actions */

    bool NitworkMainServer::startNitworkConfig(int port, const std::string & /* unused */)
    {
        boost::asio::ip::udp::endpoint endpoint =
            boost::asio::ip::udp::endpoint(boost::asio::ip::udp::v4(), boost::asio::ip::port_type(port));

        _socket.open(boost::asio::ip::udp::v4());
        if (!_socket.is_open()) {
            Logger::error("Socket not open");
            return false;
        }
        _socket.bind(endpoint);
        return true;
    }

    const std::map<enum n_actionType_t, actionSender> &NitworkMainServer::getActionToSendHandlers() const
    {
        return _actionToSendHandlers;
    }

    void NitworkMainServer::handleBodyAction(
        const struct header_s &header,
        const boost::asio::ip::udp::endpoint &endpoint)
    {
        // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast,
        // cppcoreguidelines-pro-bounds-pointer-arithmetic)
        auto *action = reinterpret_cast<struct action_s *>(_receiveBuffer.data());
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast,
        // cppcoreguidelines-pro-bounds-pointer-arithmetic)
        auto it = _actionsHandlers.find(action->magick);

        if (it == _actionsHandlers.end()) {
            Logger::error("Error: action not found");
            return;
        }
        if (it->second.first == nullptr) {
            Logger::error("Error: action handler is null");
            return;
        }
        Logger::debug(
            "Received packet from " + endpoint.address().to_string() + ":" + std::to_string(endpoint.port())
            + " with id " + std::to_string(header.id) + " and action of type "
            + std::to_string(action->magick));
        std::memmove(
            _receiveBuffer.data(),
            _receiveBuffer.data() + sizeof(struct action_s),
            _receiveBuffer.size() - sizeof(struct action_s));
        std::memset(
            _receiveBuffer.data() + _receiveBuffer.size() - sizeof(struct action_s),
            0,
            sizeof(struct action_s));
        it->second.first(it->second.second, header);
    }

    void
    NitworkMainServer::handleLobbyPidMsg(const std::any &data, boost::asio::ip::udp::endpoint &endpoint)
    {
        const struct msgReplaceLobbyPid_s &msg = std::any_cast<struct msgReplaceLobbyPid_s>(data);

        Logger::info("Lobby pid: " + std::to_string(msg.pid));
        _lobbies.erase(
            std::remove_if(
                _lobbies.begin(),
                _lobbies.end(),
                [&msg](const struct lobby_s &lobby) {
                    return std::strcmp(lobby.name, msg.name) == 0;
                }),
            _lobbies.end());
        _lobbyPids.emplace_back(msg.pid);
    }

    /* Send methods */
    void NitworkMainServer::sendListLobby(
        const boost::asio::ip::udp::endpoint &endpoint,
        const std::vector<struct lobby_s> &lobbies)
    {
        if (lobbies.empty()) {
            Logger::error("Lobbies is empty, can't send it");
            return;
        }
        struct packetListLobby_s msg = {
            .header      = {0, 0, 0, 0, static_cast<unsigned char>(lobbies.size()), 0},
            .actionLobby = {}
        };

        for (std::size_t i = 0; i < lobbies.size(); i++) {
            msg.actionLobby[i] = {
                .action = {.magick = NITWORK_LIST_LOBBY},
                .lobby  = {.magick = MAGICK_LIST_LOBBY, .lobby = lobbies[i]}
            };
        }
        Packet packet(
            msg.actionLobby[0].action.magick,
            std::make_any<struct packetListLobby_s>(msg),
            endpoint);
        addPacketToSend(packet);
    }

    void NitworkMainServer::forkProcessAndCreateLobby(
        unsigned int maxNbPlayer,
        enum gameType_e gameType,
        const std::string &name,
        const std::string &ownerIp,
        int ownerPort)
    {
#ifdef _WIN32
        std::string winName = "'" + name + "'";
        std::basic_ostringstream<TCHAR> cmdline;
        cmdline << _T(ResourcesManager::convertPath("./r-type_server.exe").c_str()) << _T(" 1 ")
                << _T(maxNbPlayer) << _T(" ") << _T(gameType) << _T(" ") << _T(winName.c_str()) << _T(" ")
                << _T(ownerIp.c_str()) << _T(" ") << _T(ownerPort);

        STARTUPINFO si = {sizeof(si)};
        PROCESS_INFORMATION pi;
    #ifdef UNICODE
        TCHAR *cmd = _wcsdup(cmdline.str().c_str());
    #else
        TCHAR *cmd = _strdup(cmdline.str().c_str());
    #endif

        if (!CreateProcess(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            Logger::error("Error: CreateProcess failed");
            free(cmd);
            return;
        }
        free(cmd);
        _lobbyPids.emplace_back(pi.dwProcessId);
#else
        pid_t c_pid = fork();

        if (c_pid == -1) {
            Logger::error("Error: fork failed");
            return;
        }
        if (c_pid == 0) {
            Logger::info("Lobby " + name + " created");
            if (execl(
                    ResourcesManager::convertPath("r-type_server").c_str(),
                    ResourcesManager::convertPath("r-type_server").c_str(),
                    "1",
                    std::to_string(maxNbPlayer).c_str(),
                    std::to_string(gameType).c_str(),
                    name.c_str(),
                    ownerIp.c_str(),
                    std::to_string(ownerPort).c_str(),
                    NULL)
                == -1) {
                Logger::error("Error: execl failed");
            }
        } else {
            _lobbyPids.emplace_back(c_pid);
        }
#endif
    }

    void NitworkMainServer::createLobby(
        unsigned int maxNbPlayer,
        const std::string &name,
        enum gameType_e gameType)
    {
        if (maxNbPlayer < 1) {
            Logger::error("Invalid number of players: " + std::to_string(maxNbPlayer));
            return;
        }
        if (name.empty()) {
            Logger::error("Invalid name: " + name);
            return;
        }
        forkProcessAndCreateLobby(maxNbPlayer, gameType, name, _ip, _socket.local_endpoint().port());
    }

    const std::vector<struct lobby_s> &NitworkMainServer::getLobbies() const
    {
        return _lobbies;
    }

    void NitworkMainServer::addLobby(const struct lobby_s &lobby)
    {
        if (lobby.name[0] == '\0') {
            Logger::error("Invalid lobby name");
            return;
        }
        if (lobby.maxNbPlayer < 1) {
            Logger::error("Invalid lobby maxNbPlayer");
            return;
        }
        if (lobby.ownerInfos.ip[0] == '\0') {
            Logger::error("Invalid lobby owner ip");
            return;
        }
        if (lobby.lobbyInfos.ip[0] == '\0') {
            Logger::error("Invalid lobby ip");
            return;
        }
        _lobbies.push_back(lobby);
    }

    void NitworkMainServer::setIpOfMainServer(const std::string &ip)
    {
        _ip = ip;
    }

    std::vector<std::string> NitworkMainServer::getAvailableIps() const
    {
        std::vector<std::string> ips;
        boost::asio::io_context io_context;
        boost::asio::ip::tcp::resolver resolver(io_context);
        boost::asio::ip::basic_resolver_results<boost::asio::ip::tcp> resolve_results = resolver.resolve(boost::asio::ip::host_name(), "");
        boost::asio::ip::basic_resolver_iterator<boost::asio::ip::tcp> iter = resolve_results.begin();
        boost::asio::ip::basic_resolver_iterator<boost::asio::ip::tcp> end = resolve_results.end();

        while (iter != end) {
            boost::asio::ip::tcp::endpoint ep = *iter;
            if (ep.address().is_v4()) {
                ips.emplace_back(ep.address().to_string());
            }
            ++iter;
        }
        return ips;
    }
} // namespace Nitwork
