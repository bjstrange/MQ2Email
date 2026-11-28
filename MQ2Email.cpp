#include <winsock2.h>
#include <ws2tcpip.h>
#include "mq/Plugin.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <string>
#include <stdexcept>
#include <algorithm>
#include <cctype>
#include <cstdio>
#pragma comment(lib, "Ws2_32.lib")

PreSetup("MQ2Email");
PLUGIN_VERSION(1.1);

namespace
{

	struct SmtpSettings
	{
		std::string server, from, to, helo;
		int port, timeout;
	};

	SmtpSettings s_settings;

	std::string s_result;
	std::mutex s_resultMutex;
	std::thread s_worker;
	std::atomic<bool> s_busy{ false }, s_stopping{ false };
	using Clock = std::chrono::steady_clock;

	std::string ReadSetting(const char* key, const char* def)
	{
		char b[2048]{};
		GetPrivateProfileStringA("SMTP", key, def, b, sizeof(b), INIFileName);
		return b;
	}

	void LoadSettings()
	{
		s_settings = { ReadSetting("Server",""),ReadSetting("From",""),ReadSetting("To",""),ReadSetting("Helo","localhost"),
		(int)GetPrivateProfileIntA("SMTP","Port",25,INIFileName),
		(int)GetPrivateProfileIntA("SMTP","Timeout",10,INIFileName) };
		s_settings.timeout = std::max(1, std::min(60, s_settings.timeout));
	}

	struct SmtpSocket
	{
		SOCKET s = INVALID_SOCKET;
		~SmtpSocket()
		{
			if (s != INVALID_SOCKET) closesocket(s);
		}
	};

	void WaitForSocket(SOCKET s, bool writing, Clock::time_point deadline)
	{
		while (!s_stopping && Clock::now() < deadline)
		{
			fd_set f;
			FD_ZERO(&f);
			FD_SET(s, &f);
			timeval tv{ 0,100000 };
			int n = select(0, writing ? nullptr : &f, writing ? &f : nullptr, nullptr, &tv);
			if (n > 0)return;
			if (n == SOCKET_ERROR)throw std::runtime_error("Socket select failed");
		}
		throw std::runtime_error("SMTP timeout or cancelled");
	}

	struct SmtpSession
	{
		SmtpSocket sock;
		Clock::time_point deadline;
		std::string pending;
		void Send(const std::string& msg)
		{
			size_t off = 0;
			while (off < msg.size())
			{
				WaitForSocket(sock.s, true, deadline);
				int n = send(sock.s, msg.data() + off, (int)(msg.size() - off), 0);
				if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)continue;
				if (n <= 0)throw std::runtime_error("SMTP send failed");
				off += n;
			}
		}
		std::string ReadLine()
		{
			for (;;)
			{
				auto p = pending.find('\n');
				if (p != std::string::npos)
				{
					auto l = pending.substr(0, p + 1);
					pending.erase(0, p + 1);
					return l;
				}
				WaitForSocket(sock.s, false, deadline);
				char b[2048];
				int n = recv(sock.s, b, sizeof(b), 0);
				if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK)continue;
				if (n <= 0)throw std::runtime_error("SMTP connection closed");
				pending.append(b, n);
				if (pending.size() > 65536)throw std::runtime_error("SMTP reply too large");
			}
		}
		void Expect(int a, int b = 0)
		{
			for (int i = 0; i < 100; i++)
			{
				auto l = ReadLine();
				if (l.size() < 4 || !isdigit((unsigned char)l[0]) || !isdigit((unsigned char)l[1]) || !isdigit((unsigned char)l[2]))throw std::runtime_error("Invalid SMTP response");
				int code = std::stoi(l.substr(0, 3));
				if (code != a && code != b)throw std::runtime_error(l.substr(0, 300));
				if (l[3] == ' ')return;
				if (l[3] != '-')break;
			}
			throw std::runtime_error("Invalid multiline reply");
		}
		void SendCommand(const std::string& s, int a, int b = 0)
		{
			Send(s + "\r\n");
			Expect(a, b);
		}
	};

	bool IsValidHeader(const std::string& s)
	{
		return !s.empty() && s.find_first_of("\r\n") == std::string::npos;
	}

	bool IsValidAddress(const std::string& s)
	{
		return IsValidHeader(s) && s.find('@') != std::string::npos && s.find_first_of("<> \t,;") == std::string::npos;
	}

	std::string FormatBody(const std::string& s)
	{
		std::string out;
		bool start = true;
		for (size_t i = 0; i < s.size(); i++)
		{
			char c = s[i];
			if (c == '\r' || c == '\n')
			{
				if (c == '\r' && i + 1 < s.size() && s[i + 1] == '\n')++i;
				out += "\r\n";
				start = true;
			}
			else
			{
				if (start && c == '.')out += '.';
				out += c;
				start = false;
			}
		}
		if (!start)out += "\r\n";
		return out;
	}

	void SendEmail(SmtpSettings c, std::string to, std::string subject, std::string body)
	{
		if (!IsValidAddress(c.from) || !IsValidAddress(to) || !IsValidHeader(subject) || !IsValidHeader(c.helo) || c.server.empty() || c.port < 1 || c.port>65535)throw std::runtime_error("Invalid SMTP settings or headers");
		addrinfo hints{}, * addresses = nullptr;
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		if (getaddrinfo(c.server.c_str(), std::to_string(c.port).c_str(), &hints, &addresses))throw std::runtime_error("SMTP DNS lookup failed");
		struct Guard
		{
			addrinfo* p;
			~Guard()
			{
				freeaddrinfo(p);
			}
		} guard{ addresses };
		SmtpSession session;
		session.deadline = Clock::now() + std::chrono::seconds(c.timeout);
		for (auto p = addresses; p && !s_stopping; p = p->ai_next)
		{
			SmtpSocket candidate;
			candidate.s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
			if (candidate.s == INVALID_SOCKET)continue;
			u_long mode = 1;
			if (ioctlsocket(candidate.s, FIONBIO, &mode))continue;
			int rc = connect(candidate.s, p->ai_addr, (int)p->ai_addrlen);
			if (rc == SOCKET_ERROR)
			{
				if (WSAGetLastError() != WSAEWOULDBLOCK)continue;
				WaitForSocket(candidate.s, true, session.deadline);
				int err = 0, len = sizeof(err);
				if (getsockopt(candidate.s, SOL_SOCKET, SO_ERROR, (char*)&err, &len) || err)continue;
			}
			session.sock.s = candidate.s;
			candidate.s = INVALID_SOCKET;
			break;
		}
		if (session.sock.s == INVALID_SOCKET)throw std::runtime_error("SMTP connect failed");
		session.Expect(220);
		session.SendCommand("EHLO " + c.helo, 250);
		session.SendCommand("MAIL FROM:<" + c.from + ">", 250);
		session.SendCommand("RCPT TO:<" + to + ">", 250, 251);
		session.SendCommand("DATA", 354);
		session.Send("From: " + c.from + "\r\nTo: " + to + "\r\nSubject: " + subject + "\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=us-ascii\r\n\r\n" + FormatBody(body) + ".\r\n");
		session.Expect(250);
		// Acceptance is final; a failed QUIT must not report a failed delivery.
		try
		{
			session.SendCommand("QUIT", 221);
		}
		catch (...)
		{
		}
	}

	void StartEmail(std::string to, std::string subject, std::string body)
	{
		if (s_busy)
		{
			WriteChatf("[MQ2Email] Already sending.");
			return;
		}
		if (s_worker.joinable())s_worker.join();
		s_busy = true;
		try
		{
			s_worker = std::thread([c = s_settings, to, subject, body]()
				{
					std::string r;
					try
					{
						SendEmail(c, to, subject, body);
						r = "Message accepted by SMTP server.";
					}
					catch (const std::exception& e)
					{
						r = std::string("Failed: ") + e.what();
					}
					{
						std::lock_guard<std::mutex> lock(s_resultMutex);
						s_result = r;
					}
					s_busy = false;
				});
		}
		catch (...)
		{
			s_busy = false;
			WriteChatf("[MQ2Email] Cannot start worker.");
		}
	}

	void CommandEmail(PSPAWNINFO, PCHAR line)
	{
		char cmd[MAX_STRING]{}, a[MAX_STRING]{}, b[MAX_STRING]{}, c[MAX_STRING]{};
		GetArg(cmd, line, 1);
		GetArg(a, line, 2);
		GetArg(b, line, 3);
		GetArg(c, line, 4);
		if (!_stricmp(cmd, "reload"))
		{
			LoadSettings();
			WriteChatf("[MQ2Email] Settings reloaded.");
		}
		else if (!_stricmp(cmd, "status"))
		{
			WriteChatf("[MQ2Email] %s:%d From=%s To=%s Busy=%s", s_settings.server.c_str(), s_settings.port, s_settings.from.c_str(), s_settings.to.c_str(), s_busy ? "yes" : "no");
		}
		else if (!_stricmp(cmd, "test"))StartEmail(s_settings.to, "MQ2Email test", "Test message from MacroQuest.");
		else if (!_stricmp(cmd, "send") && *a && *b)StartEmail(s_settings.to, a, b);
		else if (!_stricmp(cmd, "sendto") && *a && *b && *c)StartEmail(a, b, c);
		else WriteChatf("[MQ2Email] /email send \"Subject\" \"Message\" | sendto address \"Subject\" \"Message\" | test | reload | status | help");
	}
}

PLUGIN_API void InitializePlugin()
{

	LoadSettings();
	WSADATA data{};
	if (WSAStartup(MAKEWORD(2, 2), &data))
	{
		WriteChatf("[MQ2Email] Winsock initialization failed.");
		return;
	}
	s_stopping = false;
	AddCommand("/email", CommandEmail);
	WriteChatf("[MQ2Email] Loaded. /email help");
}

PLUGIN_API void OnPulse()
{

	std::string r;
	{
		std::lock_guard<std::mutex> lock(s_resultMutex);
		r.swap(s_result);
	}
	if (!r.empty())WriteChatf("[MQ2Email] %s", r.c_str());
}

PLUGIN_API void ShutdownPlugin()
{
	RemoveCommand("/email");
	s_stopping = true;
	if (s_worker.joinable())s_worker.join();
	WSACleanup();
}
