// TestWeaselIPC.cpp : Defines the entry point for the console application.
//

#include "stdafx.h"
#include <WeaselIPC.h>
#include <RimeWithWeasel.h>

#include <boost/interprocess/streams/bufferstream.hpp>
using namespace boost::interprocess;

#include <iostream>
#include <memory>

static_assert(WEASEL_IPC_GET_ACTIVE_SESSION_ID == WM_APP + 18,
              "active-session IPC command ID changed");
static_assert(WEASEL_IPC_GET_ASCII_MODE == WM_APP + 19,
              "get-ascii-mode IPC command ID changed");
static_assert(WEASEL_IPC_SET_ASCII_MODE == WM_APP + 20,
              "set-ascii-mode IPC command ID changed");

CAppModule _Module;

int console_main();
int client_main(bool interactive);
int server_main();

// usage: TestWeaselIPC.exe [/start | /stop | /console | /self-test]

int _tmain(int argc, _TCHAR* argv[]) {
  if (argc == 1)  // no args
  {
    return client_main(true);
  } else if (argc > 1 && !wcscmp(L"/self-test", argv[1])) {
    return client_main(false);
  } else if (argc > 1 && !wcscmp(L"/start", argv[1])) {
    return server_main();
  } else if (argc > 1 && !wcscmp(L"/stop", argv[1])) {
    weasel::Client client;
    if (!client.Connect()) {
      std::cerr << "server not running." << std::endl;
      return 0;
    }
    client.ShutdownServer();
    return 0;
  } else if (argc > 1 && !wcscmp(L"/console", argv[1])) {
    return console_main();
    return 0;
  }

  return -1;
}

bool launch_server() {
  int ret = (int)ShellExecute(NULL, L"open", L"TestWeaselIPC.exe", L"/start",
                              NULL, SW_NORMAL);
  if (ret <= 32) {
    std::cerr << "failed to launch server." << std::endl;
    return false;
  }
  return true;
}

bool read_buffer(LPWSTR buffer, UINT length, LPWSTR dest) {
  wbufferstream bs(buffer, length);
  bs.read(dest, WEASEL_IPC_BUFFER_LENGTH);
  return bs.good();
}

const char* wcstomb(const wchar_t* wcs) {
  const int buffer_len = 8192;
  static char buffer[buffer_len];
  WideCharToMultiByte(CP_OEMCP, NULL, wcs, -1, buffer, buffer_len, NULL, FALSE);
  return buffer;
}

int console_main() {
  weasel::Client client;
  if (!client.Connect()) {
    std::cerr << "failed to connect to server." << std::endl;
    return -2;
  }
  if (client.GetAsciiMode(0) != 1 || client.SetAsciiMode(true, 0) != 2 ||
      client.GetAsciiMode(0) != 2 || client.SetAsciiMode(false, 0) != 1) {
    std::cerr << "global mode IPC round-trip failed without a session."
              << std::endl;
    return -5;
  }
  client.StartSession();
  if (!client.Echo()) {
    std::cerr << "failed to start session." << std::endl;
    return -3;
  }

  while (std::cin.good()) {
    int ch = std::cin.get();
    if (!std::cin.good())
      break;
    bool eaten = client.ProcessKeyEvent(weasel::KeyEvent(ch, 0));
    std::cout << "server replies: " << eaten << std::endl;
    if (eaten) {
      WCHAR response[WEASEL_IPC_BUFFER_LENGTH];
      bool ret = client.GetResponseData(
          std::bind<bool>(read_buffer, std::placeholders::_1,
                          std::placeholders::_2, std::ref(response)));
      std::cout << "get response data: " << ret << std::endl;
      std::cout << "buffer reads: " << std::endl
                << wcstomb(response) << std::endl;
    }
  }

  client.EndSession();

  return 0;
}

int client_main(bool interactive) {
  // launch_server();
  Sleep(1000);
  weasel::Client client;
  if (!client.Connect()) {
    std::cerr << "failed to connect to server." << std::endl;
    return -2;
  }
  if (client.GetAsciiMode(0) != 1 || client.SetAsciiMode(true, 0) != 2 ||
      client.GetAsciiMode(0) != 2 || client.SetAsciiMode(false, 0) != 1) {
    std::cerr << "global mode IPC round-trip failed without a session."
              << std::endl;
    return -5;
  }
  client.StartSession();
  if (!client.Echo()) {
    std::cerr << "failed to login." << std::endl;
    return -3;
  }
  const DWORD active_session = client.GetActiveSessionId();
  if (!active_session || client.GetAsciiMode(active_session + 1) != 0 ||
      client.SetAsciiMode(true, active_session + 1) != 0 ||
      client.SetAsciiMode(true, active_session) != 2 ||
      client.GetAsciiMode(active_session) != 2 ||
      client.SetAsciiMode(false, active_session) != 1 ||
      client.SetAsciiMode(true, 0) != 2 || client.GetAsciiMode(0) != 2 ||
      client.SetAsciiMode(false, 0) != 1) {
    std::cerr << "session mode IPC round-trip failed." << std::endl;
    return -4;
  }
  bool eaten = client.ProcessKeyEvent(weasel::KeyEvent(L'a', 0));
  std::cout << "server replies: " << eaten << std::endl;
  if (eaten) {
    WCHAR response[WEASEL_IPC_BUFFER_LENGTH];
    bool ret = client.GetResponseData(
        std::bind<bool>(read_buffer, std::placeholders::_1,
                        std::placeholders::_2, std::ref(response)));
    std::cout << "get response data: " << ret << std::endl;
    std::cout << "buffer reads: " << std::endl
              << wcstomb(response) << std::endl;
  }
  client.EndSession();

  if (interactive) {
    system("pause");
  } else {
    std::cout << "session mode IPC round-trip passed." << std::endl;
    client.ShutdownServer();
  }
  return 0;
}

class TestRequestHandler : public weasel::RequestHandler {
 public:
  TestRequestHandler() : m_counter(0) {
    std::cerr << "handler ctor." << std::endl;
  }
  virtual ~TestRequestHandler() {
    std::cerr << "handler dtor: " << m_counter << std::endl;
  }
  DWORD FindSession(DWORD session_id) override {
    std::cerr << "FindSession: " << session_id << std::endl;
    return session_id <= m_counter ? session_id : 0;
  }
  DWORD AddSession(LPWSTR, weasel::RequestHandler::EatLine) override {
    std::cerr << "AddSession: " << m_counter + 1 << std::endl;
    return ++m_counter;
  }
  DWORD RemoveSession(DWORD session_id) override {
    std::cerr << "RemoveClient: " << session_id << std::endl;
    return 0;
  }
  DWORD GetActiveSessionId() override { return m_counter; }
  DWORD GetAsciiMode(DWORD session_id) override {
    if (!session_id)
      return m_english ? 2 : 1;
    return session_id <= m_counter ? (m_english ? 2 : 1) : 0;
  }
  DWORD SetAsciiMode(DWORD session_id, bool english) override {
    if (session_id && session_id > m_counter)
      return 0;
    m_english = english;
    return m_english ? 2 : 1;
  }
  BOOL ProcessKeyEvent(weasel::KeyEvent keyEvent,
                       DWORD session_id,
                       EatLine eat) override {
    std::cerr << "ProcessKeyEvent: " << session_id
              << " keycode: " << keyEvent.keycode << " mask: " << keyEvent.mask
              << std::endl;
    eat(std::wstring(L"Greeting=Hello, 小狼毫.\n"));
    return TRUE;
  }

 private:
  unsigned int m_counter;
  bool m_english = false;
};

int server_main() {
  HRESULT hRes = _Module.Init(NULL, GetModuleHandle(NULL));
  ATLASSERT(SUCCEEDED(hRes));

  weasel::Server server;
  // weasel::UI ui;
  // const std::unique_ptr<weasel::RequestHandler> handler(new
  // RimeWithWeaselHandler(&ui));
  const std::unique_ptr<weasel::RequestHandler> handler(new TestRequestHandler);

  server.SetRequestHandler(handler.get());
  if (!server.Start())
    return -4;
  std::cerr << "server running." << std::endl;
  int ret = server.Run();
  std::cerr << "server quitting." << std::endl;
  return ret;
}
