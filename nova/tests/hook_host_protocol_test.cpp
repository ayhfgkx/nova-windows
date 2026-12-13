#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace registry_fixture {
struct View {
  bool present = false;
  DWORD type = REG_SZ;
  std::vector<BYTE> bytes;
  unsigned opens = 0, reads = 0, closes = 0;
};
View views[2];
std::vector<REGSAM> order;
bool valid_calls = true;
void Reset() {
  views[0] = View{}; views[1] = View{}; order.clear(); valid_calls = true;
}
void Set(unsigned index, const std::wstring& value, bool terminated = true,
         DWORD type = REG_SZ) {
  auto& view = views[index]; view.present = true; view.type = type;
  const size_t bytes = (value.size() + (terminated ? 1 : 0)) * sizeof(wchar_t);
  view.bytes.resize(bytes);
  if (bytes) std::memcpy(view.bytes.data(), value.c_str(), bytes);
}
LONG WINAPI Open(HKEY root, LPCWSTR subkey, DWORD options, REGSAM access, PHKEY result) {
  const std::wstring expected = std::wstring(L"Software") + wchar_t(92) + L"Nova";
  const REGSAM view = access & (KEY_WOW64_32KEY | KEY_WOW64_64KEY);
  if (root != HKEY_LOCAL_MACHINE || !subkey || subkey != expected || options ||
      !result || (access & ~(KEY_WOW64_32KEY | KEY_WOW64_64KEY)) != KEY_QUERY_VALUE ||
      (view != KEY_WOW64_32KEY && view != KEY_WOW64_64KEY)) {
    valid_calls = false; return ERROR_INVALID_PARAMETER;
  }
  const unsigned index = view == KEY_WOW64_32KEY ? 0 : 1;
  order.push_back(view); ++views[index].opens;
  if (!views[index].present) return ERROR_FILE_NOT_FOUND;
  *result = reinterpret_cast<HKEY>(static_cast<UINT_PTR>(index + 1));
  return ERROR_SUCCESS;
}
LONG WINAPI Query(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type,
                  LPBYTE data, LPDWORD size) {
  const UINT_PTR handle = reinterpret_cast<UINT_PTR>(key);
  if (handle < 1 || handle > 2 || !name || std::wstring(name) != L"WeaselRoot" ||
      reserved || !type || !data || !size) {
    valid_calls = false; return ERROR_INVALID_PARAMETER;
  }
  auto& view = views[handle - 1]; ++view.reads;
  *type = view.type;
  if (*size < view.bytes.size()) {
    *size = static_cast<DWORD>(view.bytes.size()); return ERROR_MORE_DATA;
  }
  *size = static_cast<DWORD>(view.bytes.size());
  if (*size) std::memcpy(data, view.bytes.data(), *size);
  return ERROR_SUCCESS;
}
LONG WINAPI Close(HKEY key) {
  const UINT_PTR handle = reinterpret_cast<UINT_PTR>(key);
  if (handle < 1 || handle > 2) { valid_calls = false; return ERROR_INVALID_HANDLE; }
  ++views[handle - 1].closes; return ERROR_SUCCESS;
}
}

#define RegOpenKeyExW registry_fixture::Open
#define RegQueryValueExW registry_fixture::Query
#define RegCloseKey registry_fixture::Close
#include <NovaKeyHookHost.h>
#undef RegOpenKeyExW
#undef RegQueryValueExW
#undef RegCloseKey

bool RegistryTests() {
  using namespace registry_fixture;
  unsigned checks = 0;
  const auto check = [&](bool value, const char* why) {
    ++checks;
    if (!value) std::fprintf(stderr, "FAIL registry view: %s\n", why);
    return value;
  };
  const auto read = [] { return nova::keyhookhost::detail::InstallRoot(); };
  Reset(); Set(0, L"C:/Nova32/"); Set(1, L"C:/Nova64/");
  if (!check(read() == L"C:/Nova32", "32-bit view wins") ||
      !check(order == std::vector<REGSAM>{KEY_WOW64_32KEY}, "64-bit view untouched after valid32") ||
      !check(views[0].reads == 1 && views[0].closes == 1 && valid_calls, "query shape/close32")) return false;
  Reset(); Set(1, L"C:/Nova64/");
  if (!check(read() == L"C:/Nova64", "missing32 falls back64") ||
      !check(order == std::vector<REGSAM>{KEY_WOW64_32KEY, KEY_WOW64_64KEY}, "explicit fixed view order") ||
      !check(!views[0].reads && views[1].reads == 1 && views[1].closes == 1 && valid_calls, "missing view not queried")) return false;
  Reset(); Set(0, L""); Set(1, L"");
  if (!check(read().empty(), "empty roots rejected") ||
      !check(views[0].closes == 1 && views[1].closes == 1 && valid_calls, "empty handles closed")) return false;
  Reset(); Set(0, L""); Set(1, L"D:/Nova64");
  if (!check(read() == L"D:/Nova64", "empty32 falls back64")) return false;
  Reset(); Set(0, L"C:/MissingNul", false); Set(1, L"D:/MissingNul", false);
  if (!check(read().empty(), "REG_SZ missing terminators rejected") ||
      !check(views[0].closes == 1 && views[1].closes == 1 && valid_calls, "malformed handles closed")) return false;
  Reset(); Set(0, L"C:/MissingNul", false); Set(1, L"D:/Valid64");
  if (!check(read() == L"D:/Valid64", "malformed32 falls back64")) return false;
  Reset(); Set(0, L"C:/Expandable", true, REG_EXPAND_SZ);
  if (!check(read().empty(), "non REG_SZ rejected")) return false;
  Reset();
  if (!check(read().empty() && valid_calls, "both views absent rejected")) return false;
  std::printf("PASS production InstallRoot registry mocks (%u checks, no real registry I/O)\n", checks);
  return true;
}
bool HeartbeatOwnershipTest() {
  using namespace nova::keyhookhost;
  KeyState state;
  if (!state.Process({VK_LCONTROL}, kCtrl, 0, 1, true).swallow) return false;
  // Same-context heartbeat awaiting ACK keeps processing under the previous lease.
  Lease lease; Identity id{1, 2, 3, 4};
  if (!lease.Accept(id, 1, 100, true, false)) return false;
  const DWORD prior = lease.updated;
  if (!lease.Accept(id, 2, 200, true, false)) return false;
  lease.updated = prior;
  if (!state.Process({VK_LCONTROL, 0, false, true}, kCtrl, 0, 1, lease.Live(201, true, true)).swallow)
    return false;
  if (state.Process({'A'}, kCtrl, 0, 1, true).swallow || state.Physical()) return false;
  state.down[VK_LCONTROL] = true;
  state.Process({VK_LSHIFT}, kCtrl, 0, 1, true);
  if (state.Process({'A'}, kCtrl, 0, 1, true).swallow) return false;
  if (lease.Live(1101, true, true)) return false;
  std::puts("PASS heartbeat ACK preserves previous lease release and extra-modifier tracking");
  return true;
}
bool RpcTests() {
  using namespace nova::keyhookhost;
  RpcRequest request{}; request.magic = kRpcMagic; request.version = kVersion;
  request.tag = kSnapshotTag; request.bytes = sizeof(Snapshot); request.nonce = 99;
  Snapshot snapshot{}; snapshot.pid = 123;
  std::memcpy(request.payload, &snapshot, sizeof(snapshot));
  if (!ValidRpc(request, 123) || ValidRpc(request, 456) || ValidRpc(request, 0)) return false;
  request.tag = kStopTag; request.bytes = sizeof(StopRequest);
  StopRequest stop{sizeof(StopRequest), kVersion, 234, 1};
  std::memcpy(request.payload, &stop, sizeof(stop));
  if (!ValidRpc(request, 234) || ValidRpc(request, 123)) return false;
  request.bytes = sizeof(Snapshot);
  if (ValidRpc(request, 234)) return false;
  request.tag = 0;
  if (ValidRpc(request, 234)) return false;
  request.tag = kPollTag; request.bytes = sizeof(PollRequest);
  PollRequest poll{}; poll.pid = 345;
  std::memcpy(request.payload, &poll, sizeof(poll));
  if (!ValidRpc(request, 345) || ValidRpc(request, 234)) return false;
  request.nonce = 0;
  if (ValidRpc(request, 345)) return false;
  std::puts("PASS fixed RPC actual-PID, tag, size and nonce validation");
  return true;
}
int main() {
  const int rc = nova::keyhookhost::RunSelfTest();
  std::printf("%s shared production key state/lease/FIFO tests (%d)\n", rc ? "FAIL" : "PASS", rc);
  return rc ? rc : RegistryTests() && RpcTests() && HeartbeatOwnershipTest() ? 0 : 100;
}
