// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

#include "Friends.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <functional>
#include <map>
#include <mutex>
#include <random>

#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

#include "Log.h"
#include "Netplay.h"
#include "Portable.h"  // ((02.04) the chats' folder: the player's data)

namespace Friends
{
namespace
{
using NetProto::FriendAction;
using NetProto::FriendActivity;
using NetProto::FriendEntry;
using NetProto::FriendListKind;
using NetProto::FriendPushKind;
using NetProto::FriendResult;
using NetProto::Reader;
using NetProto::Type;
using NetProto::Writer;

constexpr double FIRST_PING = 4.0;       // s after the identity came: the app's start isn't slowed
constexpr double PING_SOON = 3.0;        // a change of what we do: told this soon, not sooner
constexpr double LISTS_EVERY = 15.0;     // the page's lists, asked again
constexpr double ANSWER_AGAIN = 2.0;     // a question without its answer, asked again (3 times)
constexpr double COOKIE_FRESH = 90.0;    // the server's cookie (its lifetime: 120 s)
constexpr double LOOKUP_AGAIN = 3600.0;

double Now()
{
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Ask  // a question on its way: its packet, sent again until its answer comes
{
  std::vector<uint8_t> packet;
  uint32_t nonce = 0;
  double sent = 0.0;
  int tries = 0;
  // An action's (TakeResults): what it was.
  bool act = false;
  FriendAction action = FriendAction::Request;
  std::string code;
  // A list's: its kind and page.
  int kind = -1, page = 0;
};

struct Shared
{
  std::mutex mutex;
  bool started = false;
  double started_at = 0.0;
  std::string data_dir;
  // Who we are, what we do.
  uint8_t key[NetProto::WORLD_KEY_SIZE] = {};
  bool has_key = false;
  std::string nick;
  bool show_country = true, show_status = true, show_connected = true;
  FriendActivity activity = FriendActivity::Menu;
  std::string console, game;
  bool changed = false;  // (told at the next ping, soon)
  // The server's.
  View view;
  uint32_t news = 0;
  bool want_lists = false, lists_now = false, want_connected = false;
  bool codes_stale = false;  // ((02.15) the friends' list changed since it came: asked again for their codes)
  // The menu's questions, waiting for the thread.
  std::deque<Ask> todo;
  std::vector<Result> results;
  std::vector<Notice> notices;
  std::vector<uint32_t> invites_noticed;  // (an invitation once: its push, or the list)
  Notice last_invite;                     // the newest (LastInvite: the game's notice)
  uint32_t last_invite_serial = 0;
  // ((02.04) The chats kept (Friends.h's Chat): each friend's messages, oldest first, and when each was last shown -
  // read from their folder once, at the first use.)
  struct Kept
  {
    std::string nick;
    std::deque<ChatLine> lines;
  };
  std::map<std::string, Kept> chats;
  std::map<std::string, int64_t> chat_read;
  bool chats_loaded = false;
  std::string chats_dir;
} s;

std::string Trim(const std::string& text)
{
  size_t a = 0, b = text.size();
  while (a < b && std::isspace(static_cast<unsigned char>(text[a])))
    a++;
  while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1])))
    b--;
  return text.substr(a, b - a);
}

std::string IniPath()
{
  return s.data_dir + "/friends.ini";
}

void SaveLocked()
{
  FILE* f = std::fopen(IniPath().c_str(), "wb");
  if (!f)
    return;
  std::fprintf(f,
               "# EmuSuNi's friends (src/Friends.h): show_status=0 - my friends see me offline; show_connected=0 - I'm "
               "not on the Online tab's Connected page\nshow_status=%d\nshow_connected=%d\n",
               s.show_status ? 1 : 0, s.show_connected ? 1 : 0);
  std::fclose(f);
}

// ---- (02.04) The chats kept ----
// A friend's code as a file's name: its letters and digits only ("" none: not kept).
std::string ChatName(const std::string& code)
{
  std::string name;
  for (const char c : code)
  {
    if (std::isalnum(static_cast<unsigned char>(c)))
      name += c;
  }
  return name.size() > 32 ? std::string() : name;
}

// A field of a line: no tab, no line break.
std::string ChatField(const std::string& text)
{
  std::string out = text;
  for (char& c : out)
  {
    if (c == '\t' || c == '\n' || c == '\r')
      c = ' ';
  }
  return out;
}

std::string ChatLineText(const ChatLine& l)
{
  return std::to_string(l.time) + "\t" + (l.mine ? "1" : "0") + "\t" + ChatField(l.nick) + "\t" + ChatField(l.text) +
         "\n";
}

void SaveChatReadLocked()
{
  std::string text = "# EmuSuNi: when each friend's chat was last shown (Unix seconds)\n";
  for (const auto& [code, when] : s.chat_read)
    text += code + "=" + std::to_string(when) + "\n";
  if (!WriteTextFile(s.chats_dir + "/read.ini", text))
    LogLine("friends: chats: read.ini couldn't be written");
}

void LoadChatsLocked()
{
  if (s.chats_loaded)
    return;
  s.chats_loaded = true;
  s.chats_dir = Portable::UserDir() + "/chats";
  std::error_code ec;
  size_t count = 0;
  for (std::filesystem::directory_iterator it(s.chats_dir, ec), end; !ec && it != end; it.increment(ec))
  {
    const std::string file = it->path().filename().string();
    if (file.size() < 5 || file.compare(file.size() - 4, 4, ".txt") != 0)
      continue;
    const std::string code = ChatName(file.substr(0, file.size() - 4));
    if (code.empty())
      continue;
    std::istringstream lines(ReadTextFile(it->path().string()));
    Shared::Kept& kept = s.chats[code];
    for (std::string line; std::getline(lines, line);)
    {
      const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1),
                   c = b == std::string::npos ? b : line.find('\t', b + 1);
      if (c == std::string::npos)
        continue;
      ChatLine l;
      l.time = std::strtoll(line.substr(0, a).c_str(), nullptr, 10);
      l.mine = line.compare(a + 1, b - a - 1, "1") == 0;
      l.nick = line.substr(b + 1, c - b - 1);
      l.text = line.substr(c + 1);
      if (!l.nick.empty())
        kept.nick = l.nick;  // (the friend's, as it was then)
      kept.lines.push_back(std::move(l));
    }
    while (kept.lines.size() > CHAT_KEPT)
      kept.lines.pop_front();
    if (kept.lines.empty())
      s.chats.erase(code);
    else
      count++;
  }
  std::istringstream read(ReadTextFile(s.chats_dir + "/read.ini"));
  for (std::string line; std::getline(read, line);)
  {
    const size_t eq = line.find('=');
    if (!line.empty() && line[0] != '#' && eq != std::string::npos)
      s.chat_read[line.substr(0, eq)] = std::strtoll(line.substr(eq + 1).c_str(), nullptr, 10);
  }
  LogF("friends: chats: %zu kept (%s)", count, s.chats_dir.c_str());
}

// A message to or from a friend: kept with its chat, at the end of its file (written again with its last CHAT_KEPT once
// it has 50 more).
void KeepChatLocked(const std::string& code, const std::string& nick, const std::string& text, bool mine)
{
  LoadChatsLocked();
  const std::string name = ChatName(code);
  if (name.empty() || text.empty())
    return;
  ChatLine l;
  l.time = static_cast<int64_t>(std::time(nullptr));
  l.mine = mine;
  l.nick = nick;  // (the friend's on every line: ours show as "You")
  l.text = text;
  Shared::Kept& kept = s.chats[name];
  if (!nick.empty())
    kept.nick = nick;
  kept.lines.push_back(l);
  MakeDirs(s.chats_dir);
  const std::string path = s.chats_dir + "/" + name + ".txt";
  if (kept.lines.size() > CHAT_KEPT + 50)
  {
    while (kept.lines.size() > CHAT_KEPT)
      kept.lines.pop_front();
    std::string all;
    for (const ChatLine& one : kept.lines)
      all += ChatLineText(one);
    if (!WriteTextFile(path, all))
      LogLine("friends: chats: a chat's file couldn't be written");
    return;
  }
  if (FILE* f = std::fopen(path.c_str(), "ab"))
  {
    const std::string line = ChatLineText(l);
    std::fwrite(line.data(), 1, line.size(), f);
    std::fclose(f);
  }
  else
    LogLine("friends: chats: a chat's file couldn't be written");
}

uint32_t RandomNumber()
{
  static std::mt19937 rng(static_cast<uint32_t>(Now() * 1e6) ^
                          static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&rng)));
  return rng();
}

sockaddr_in ToSockaddr(uint32_t ip, uint16_t port)
{
  sockaddr_in a;
  std::memset(&a, 0, sizeof(a));
#ifdef __PS4__
  a.sin_len = sizeof(a);
#endif
  a.sin_family = AF_INET;
  a.sin_port = static_cast<uint16_t>((port >> 8) | (port << 8));
  a.sin_addr.s_addr = __builtin_bswap32(ip);
  return a;
}

// ---- The thread's own (no lock needed) ----
struct Link
{
  int fd = -1;
  uint32_t ip = 0;
  uint16_t port = 0;
  double looked_up = -1e9;
  uint8_t cookie[NetProto::COOKIE_SIZE] = {};
  double cookie_at = -1e9;
  uint32_t hello_nonce = 0;
  double hello_sent = -1e9;
  uint32_t token = 0;  // this run's push token
  uint32_t ping_nonce = 0;
  double last_ping = -1e9, first_unanswered = 0.0, next_lists = 0.0;
  std::vector<Ask> waiting;  // questions sent, their answers not in
  // Each list as its pages come.
  std::vector<FriendEntry> building[KINDS];
  int pages[KINDS] = {};
  int older_more = -1;            // ((01.99) Connected's count, its last page's)
  std::string connected_logged;  // ((01.99) its log line, again when it changes - its count of older ones by 5)
  int connected_logged_more = -2;
} L;

bool Server(const std::string& data_dir)
{
  if (L.ip != 0 && Now() - L.looked_up < LOOKUP_AGAIN)
    return true;
  L.looked_up = Now();
  const std::vector<std::string> servers = Netplay::MainServers(data_dir, 12.0);
  if (servers.empty())
    return false;
  const std::string where = Trim(servers.front());
  const size_t colon = where.rfind(':');
  const std::string host = colon == std::string::npos ? where : where.substr(0, colon);
  const long p = colon == std::string::npos ? 0 : std::strtol(where.c_str() + colon + 1, nullptr, 10);
  L.port = p > 0 && p < 65536 ? static_cast<uint16_t>(p) : NetProto::DEFAULT_PORT;
  L.ip = host.empty() ? 0 : Netplay::LookUp(host);
  return L.ip != 0;
}

bool Socket()
{
  if (L.fd >= 0)
    return true;
  L.fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (L.fd < 0)
    return false;
  uint32_t local = 0;
#ifndef __PS4__
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (const char* bind_to = std::getenv("EMUSUNI_FRIENDS_BIND"))
  {
    if (std::sscanf(bind_to, "%u.%u.%u.%u", &a, &b, &c, &d) == 4)
      local = (a << 24) | (b << 16) | (c << 8) | d;
  }
#endif
  const sockaddr_in any = ToSockaddr(local, 0);
  if (bind(L.fd, reinterpret_cast<const sockaddr*>(&any), sizeof(any)) != 0)
  {
    close(L.fd);
    L.fd = -1;
    return false;
  }
  const int flags = fcntl(L.fd, F_GETFL, 0);
  fcntl(L.fd, F_SETFL, (flags < 0 ? 0 : flags) | O_NONBLOCK);
  return true;
}

void SendPacket(const uint8_t* data, size_t size)
{
  const sockaddr_in to = ToSockaddr(L.ip, L.port);
  sendto(L.fd, data, size, 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

void Hello()
{
  if (Now() - L.hello_sent < ANSWER_AGAIN)
    return;
  L.hello_nonce = RandomNumber();
  L.hello_sent = Now();
  uint8_t buf[64];
  Writer w(buf, sizeof(buf));
  w.Header(Type::Hello);
  w.U32(L.hello_nonce);
  w.PadTo(NetProto::HELLO_SIZE);
  SendPacket(buf, w.Size());
}

bool CookieFresh()
{
  return Now() - L.cookie_at < COOKIE_FRESH;
}

// A question (a list's, an action's) with the cookie: its packet made when sent (the cookie may be newer by then).
void SendAsk(Ask& a)
{
  if (a.packet.size() >= NetProto::HEADER + NetProto::COOKIE_SIZE)
    std::memcpy(a.packet.data() + NetProto::HEADER, L.cookie, NetProto::COOKIE_SIZE);
  SendPacket(a.packet.data(), a.packet.size());
  a.sent = Now();
  a.tries++;
}

void Ping(const uint8_t* key, uint8_t flags, const std::string& nick, FriendActivity activity,
          const std::string& console, const std::string& game)
{
  L.ping_nonce = RandomNumber();
  L.last_ping = Now();
  if (L.first_unanswered <= 0.0)
    L.first_unanswered = Now();
  uint8_t buf[NetProto::FRIEND_PING_SIZE + 8];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendPing);
  w.U8(NetProto::FRIENDS_VERSION);
  w.U32(L.ping_nonce);
  w.Bytes(key, NetProto::WORLD_KEY_SIZE);
  w.U32(L.token);
  w.U8(flags);
  w.Str(nick, NetProto::MAX_NICK);
  w.U8(static_cast<uint8_t>(activity));
  w.Str(console, NetProto::MAX_CONSOLE);
  w.Str(game, NetProto::MAX_TOP_TITLE);
  w.PadTo(NetProto::FRIEND_PING_SIZE);
  if (w.Ok())
    SendPacket(buf, w.Size());
}

Ask ListAsk(const uint8_t* key, int kind, int page)
{
  Ask a;
  a.nonce = RandomNumber();
  a.kind = kind;
  a.page = page;
  uint8_t buf[96];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendList);
  w.Bytes(L.cookie, NetProto::COOKIE_SIZE);
  w.U32(a.nonce);
  w.Bytes(key, NetProto::WORLD_KEY_SIZE);
  w.U8(static_cast<uint8_t>(kind));
  w.U8(static_cast<uint8_t>(page));
  // ((01.99) Connected: the players of the versions without the friends too - a server before it reads no further.)
  if (kind == static_cast<int>(FriendListKind::Connected))
    w.U8(NetProto::FRIEND_LIST_OLDER);
  a.packet.assign(buf, buf + w.Size());
  return a;
}

// ---- Answers ----
void OnPong(Reader& r)
{
  const uint32_t nonce = r.U32();
  const std::string code = r.Str(NetProto::PLAYER_CODE_SIZE);
  const int friends = r.U8(), online = r.U8(), incoming = r.U8(), invites = r.U8();
  const uint32_t news = r.U32();
  if (!r.Ok() || nonce != L.ping_nonce)
    return;
  // ((02.15) Our nickname as the others see it, another's or not (its tail; a server before it says nothing).
  bool nick_said = false, nick_taken = false;
  std::string nick_shown;
  if (r.Left() > 0)
  {
    Reader x = r;
    if (x.U8() == NetProto::PONG_NICK)
    {
      const uint8_t status = x.U8();
      const std::string shown = NetProto::CleanNick(x.Str(NetProto::MAX_NICK));
      if (x.Ok())
      {
        nick_said = true;
        nick_taken = status == NetProto::NICK_TAKEN;
        nick_shown = shown;
      }
    }
  }
  L.first_unanswered = 0.0;
  std::lock_guard lock(s.mutex);
  View& v = s.view;
  if (!v.answered || v.code != code)
    LogF("friends: the server knows us as %s (%d friend(s), %d online, %d request(s), %d invitation(s))",
         code.c_str(), friends, online, incoming, invites);
  const bool changed = !v.answered || v.code != code || v.friends != friends || v.online != online ||
                       v.incoming != incoming || v.invites != invites || news != s.news;
  v.answered = true;
  v.asked_for = 0.0;
  v.code = code;
  if (nick_said && (nick_taken != v.nick_taken || nick_shown != v.nick_shown))
    LogF("friends: our nickname %s (shown as %s)", nick_taken ? "is another player's" : "is ours", nick_shown.c_str());
  if (nick_said)
  {
    v.nick_taken = nick_taken;
    v.nick_shown = nick_shown;
  }
  if (news != s.news && friends > 0)
    s.codes_stale = true;  // ((02.15) the friends' codes asked for again)
  v.friends = friends;
  v.online = online;
  v.incoming = incoming;
  v.invites = invites;
  if (news != s.news || (invites > 0 && !v.listed[static_cast<int>(FriendListKind::Invites)]))
    L.next_lists = 0.0;  // (the lists asked again: a change, an invitation not seen)
  s.news = news;
  if (changed)
    v.serial++;
}

void OnListAnswer(Reader& r)
{
  const uint32_t nonce = r.U32();
  const int kind_byte = r.U8(), page = r.U8(), pages = r.U8(), count = r.U8();
  // ((01.99) Its entries with their versions, the count after them: a server of 01.99 on, asked so.)
  const bool with_older = (kind_byte & NetProto::FRIEND_KIND_OLDER) != 0;
  const int kind = kind_byte & ~NetProto::FRIEND_KIND_OLDER;
  if (!r.Ok() || kind >= KINDS)
    return;
  const auto it = std::find_if(L.waiting.begin(), L.waiting.end(),
                               [&](const Ask& a) { return a.nonce == nonce && a.kind == kind; });
  if (it == L.waiting.end())
    return;
  L.waiting.erase(it);
  std::vector<FriendEntry> got;
  for (int i = 0; i < count && r.Ok(); i++)
    got.push_back(NetProto::ReadFriendEntry(r, static_cast<FriendListKind>(kind), with_older));
  int older_more = -1;
  if (with_older)
  {
    const uint16_t more = r.U16();
    older_more = more == NetProto::FRIEND_OLDER_UNKNOWN ? -1 : more;
  }
  if (!r.Ok())
    return;
  if (kind == static_cast<int>(FriendListKind::Connected))
    L.older_more = older_more;
  if (page == 0)
    L.building[kind].clear();
  L.building[kind].insert(L.building[kind].end(), got.begin(), got.end());
  L.pages[kind] = pages;
  if (page + 1 < pages)
    return;  // (the next page asked by the loop)
  std::lock_guard lock(s.mutex);
  View& v = s.view;
  v.lists[kind] = L.building[kind];
  v.listed[kind] = true;
  v.serial++;
  if (kind == static_cast<int>(FriendListKind::Search))
    LogF("friends: the search found %zu player(s)", v.lists[kind].size());
  // ((01.99, the owner's 01.98: Connected empty "siendo que hay salas abiertas") What the server said of Connected, in
  // the log - again when it changes.)
  if (kind == static_cast<int>(FriendListKind::Connected))
  {
    v.older_more = L.older_more;
    int with = 0, older = 0;
    for (const FriendEntry& e : v.lists[kind])
      (e.relation == NetProto::FRIEND_RELATION_OLDER ? older : with)++;
    const std::string said =
        "friends: Connected: " + std::to_string(with) + " player(s) with the friends, " + std::to_string(older) +
        " host(s) of rooms of older versions; ";
    const int more = L.older_more;
    const bool more_moved = (more < 0) != (L.connected_logged_more < 0) || std::abs(more - L.connected_logged_more) >= 5;
    if (said != L.connected_logged || more_moved)
    {
      L.connected_logged = said;
      L.connected_logged_more = more;
      LogLine(said + (more < 0 ? std::string("the others of older versions not counted (a server before 01.99)") :
                                 std::to_string(more) + " more online with older versions (not listed)"));
    }
  }
  // (An invitation whose news was lost: noticed from the list, once.)
  if (kind == static_cast<int>(FriendListKind::Invites))
  {
    for (const FriendEntry& e : v.lists[kind])
    {
      if (std::find(s.invites_noticed.begin(), s.invites_noticed.end(), e.id) != s.invites_noticed.end())
        continue;
      s.invites_noticed.push_back(e.id);
      Notice n;
      n.kind = FriendPushKind::Invite;
      n.code = e.code;
      n.nick = e.nick;
      n.country = e.country;
      n.id = e.id;
      n.room = e.room;
      n.console = e.console;
      n.game = e.game;
      n.until = Now() + e.left;
      s.notices.push_back(n);
      s.last_invite = n;
      s.last_invite_serial++;
      LogF("friends: %s invites us to room %s (%s), from the list", e.nick.c_str(), e.room.c_str(), e.game.c_str());
    }
  }
}

void OnActAnswer(Reader& r)
{
  const uint32_t nonce = r.U32();
  const uint8_t action = r.U8(), result = r.U8();
  const std::string code = r.Str(NetProto::PLAYER_CODE_SIZE);
  if (!r.Ok())
    return;
  const auto it = std::find_if(L.waiting.begin(), L.waiting.end(), [&](const Ask& a) { return a.nonce == nonce; });
  if (it == L.waiting.end())
    return;
  L.waiting.erase(it);
  Result res;
  res.action = static_cast<FriendAction>(action);
  res.result = static_cast<FriendResult>(result);
  res.code = code;
  LogF("friends: action %u about %s: %u", action, code.c_str(), result);
  std::lock_guard lock(s.mutex);
  s.results.push_back(res);
  s.changed = true;    // (a ping soon: the counts as they are now)
  L.next_lists = 0.0;  // (the lists as they are now)
}

void OnPush(Reader& r)
{
  const uint32_t token = r.U32();
  const uint8_t kind = r.U8();
  Notice n;
  n.kind = static_cast<FriendPushKind>(kind);
  n.code = r.Str(NetProto::PLAYER_CODE_SIZE);
  n.nick = NetProto::CleanNick(r.Str(NetProto::MAX_NICK));
  n.country = NetProto::CleanCountry(r.Str(NetProto::COUNTRY_SIZE));
  if (n.kind == FriendPushKind::Invite)
  {
    n.id = r.U32();
    n.room = r.Str(NetProto::CODE_LENGTH);
    n.console = r.Str(NetProto::MAX_CONSOLE);
    n.game = NetProto::CleanText(r.Str(NetProto::MAX_TOP_TITLE), NetProto::MAX_TOP_TITLE, "");
    n.until = Now() + r.U16();
  }
  else if (n.kind == FriendPushKind::Answered)
    n.yes = r.U8() != 0;
  else if (n.kind == FriendPushKind::Message)
    n.text = NetProto::CleanText(r.Str(NetProto::MAX_FRIEND_MESSAGE), NetProto::MAX_FRIEND_MESSAGE, "");  // ((02.02))
  if (!r.Ok() || token != L.token || kind < 1 || kind > static_cast<uint8_t>(FriendPushKind::Message) ||
      (n.kind == FriendPushKind::Message && n.text.empty()))
    return;
  std::lock_guard lock(s.mutex);
  if (n.kind == FriendPushKind::Invite)
  {
    if (std::find(s.invites_noticed.begin(), s.invites_noticed.end(), n.id) != s.invites_noticed.end())
      return;
    s.invites_noticed.push_back(n.id);
    if (s.invites_noticed.size() > 200)
      s.invites_noticed.erase(s.invites_noticed.begin());
  }
  static const char* const KINDS_SAID[] = {"", "a friend request from", "accepted by", "an invitation to room",
                                           "an answer to our invitation from", "no longer a friend:",
                                           "a message from"};  // ((02.02) its words never in the log)
  LogF("friends: %s %s%s%s", KINDS_SAID[kind],
       n.kind == FriendPushKind::Invite ? (n.room + " (" + n.game + ") from ").c_str() : "", n.nick.c_str(),
       n.kind == FriendPushKind::Answered ? (n.yes ? " (yes)" : " (no)") : "");
  s.notices.push_back(n);
  if (n.kind == FriendPushKind::Message)
  {
    Message m;
    m.code = n.code;
    m.nick = n.nick;
    m.text = n.text;
    m.at = Now();
    s.view.messages.insert(s.view.messages.begin(), m);
    if (s.view.messages.size() > MESSAGES_KEPT)
      s.view.messages.resize(MESSAGES_KEPT);
    s.view.serial++;
    KeepChatLocked(n.code, n.nick, n.text, false);  // ((02.04) kept with its chat)
  }
  s.changed = true;  // (a ping soon: the counts as they are now)
  if (n.kind == FriendPushKind::Invite)
  {
    s.last_invite = n;
    s.last_invite_serial++;
  }
  L.next_lists = 0.0;
}

void Receive()
{
  uint8_t buf[NetProto::MAX_PACKET];
  while (true)
  {
    sockaddr_in from{};
    socklen_t len = sizeof(from);
    const ssize_t n = recvfrom(L.fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &len);
    if (n <= 0)
      return;
    // (The main server's only.)
    if (__builtin_bswap32(from.sin_addr.s_addr) != L.ip)
      continue;
    uint8_t version = 0;
    if (!NetProto::IsOurs(buf, static_cast<size_t>(n), &version) || version != NetProto::VERSION)
      continue;
    Reader r(buf + NetProto::HEADER, static_cast<size_t>(n) - NetProto::HEADER);
    switch (static_cast<Type>(buf[3]))
    {
    case Type::Cookie:
    {
      const uint32_t nonce = r.U32();
      const uint8_t* cookie = r.Bytes(NetProto::COOKIE_SIZE);
      if (r.Ok() && cookie && nonce == L.hello_nonce)
      {
        std::memcpy(L.cookie, cookie, NetProto::COOKIE_SIZE);
        L.cookie_at = Now();
      }
      break;
    }
    case Type::FriendPong:
      OnPong(r);
      break;
    case Type::FriendListAnswer:
      OnListAnswer(r);
      break;
    case Type::FriendActAnswer:
      OnActAnswer(r);
      break;
    case Type::FriendPush:
      OnPush(r);
      break;
    default:
      break;
    }
  }
}

void* Thread(void*)
{
  L.token = RandomNumber() | 1u;
  double identity_at = -1.0;
  while (true)
  {
    // What the menu set (a copy: the network without the lock).
    uint8_t key[NetProto::WORLD_KEY_SIZE];
    std::string data_dir, nick, console, game;
    bool has_key = false, show_country = true, show_status = true, want_lists = false, changed = false;
    bool show_connected = true, want_connected = false;
    bool pending = false, need_codes = false;
    FriendActivity activity = FriendActivity::Menu;
    int friends = 0, incoming = 0, invites = 0;
    std::vector<Ask> todo;
    {
      std::lock_guard lock(s.mutex);
      std::memcpy(key, s.key, sizeof(key));
      has_key = s.has_key;
      data_dir = s.data_dir;
      nick = s.nick;
      show_country = s.show_country;
      show_status = s.show_status;
      show_connected = s.show_connected;
      want_connected = s.want_connected;
      activity = s.activity;
      console = s.console;
      game = s.game;
      want_lists = s.want_lists;
      if (s.lists_now)
        L.next_lists = 0.0;
      s.lists_now = false;
      changed = s.changed;  // (cleared once told: a ping)
      friends = s.view.friends;
      // ((02.15) The friends' codes for their mark: their list whenever we have friends and it isn't here, or changed.)
      need_codes = friends > 0 && (s.codes_stale || !s.view.listed[static_cast<int>(FriendListKind::Friends)]);
      incoming = s.view.incoming;
      invites = s.view.invites;
      pending = !s.todo.empty();
      if (CookieFresh())
      {
        while (!s.todo.empty())
        {
          todo.push_back(s.todo.front());
          s.todo.pop_front();
        }
      }
      if (L.first_unanswered > 0.0)
        s.view.asked_for = Now() - L.first_unanswered;
    }
    if (!has_key)
    {
      usleep(250 * 1000);
      continue;
    }
    if (identity_at < 0.0)
      identity_at = Now();
    if (Now() - identity_at < FIRST_PING || !Server(data_dir) || !Socket())
    {
      usleep(250 * 1000);
      continue;
    }
    const double now = Now();
    // The presence: every FRIEND_PING_EVERY while it matters - friends, news, a page shown, Connected -,
    // FRIEND_PING_IDLE else; a change told soon.
    const bool active = friends > 0 || incoming > 0 || invites > 0 || want_lists || want_connected || show_connected;
    const double every = active ? NetProto::FRIEND_PING_EVERY : NetProto::FRIEND_PING_IDLE;
    if (now - L.last_ping >= every || (changed && now - L.last_ping >= PING_SOON) ||
        (L.first_unanswered > 0.0 && now - L.last_ping >= 6.0 && now - L.first_unanswered < 30.0))
    {
      const uint8_t flags = static_cast<uint8_t>((show_status ? NetProto::FRIEND_SHOW_STATUS : 0) |
                                                 (show_country ? 0 : NetProto::FRIEND_NO_COUNTRY) |
                                                 (show_connected ? NetProto::FRIEND_SHOW_CONNECTED : 0) |
                                                 NetProto::FRIEND_TAKES_MESSAGES);  // ((02.02))
      const bool tell_game = show_status || show_connected;
      Ping(key, flags, nick, activity, tell_game ? console : std::string(), tell_game ? game : std::string());
      std::lock_guard lock(s.mutex);
      s.changed = false;
    }
    // The cookie, for the questions (the lists while the page shows, the menu's actions).
    const bool need_cookie = pending || want_lists || want_connected || !L.waiting.empty() ||
                             ((invites > 0 || need_codes) && now >= L.next_lists);
    if (need_cookie && !CookieFresh())
      Hello();
    if (CookieFresh())
    {
      for (Ask& a : todo)
      {
        // (Its packet made with an old cookie, or none: this one's.)
        SendAsk(a);
        L.waiting.push_back(a);
      }
      todo.clear();
      if ((want_lists || want_connected || invites > 0 || need_codes) && now >= L.next_lists)
      {
        L.next_lists = now + LISTS_EVERY;
        if (need_codes)
        {
          std::lock_guard lock(s.mutex);
          s.codes_stale = false;
        }
        for (int kind = 0; kind < KINDS; kind++)
        {
          // (The friends' lists for their page - the invitations whenever there are some -, Connected for its own.)
          const bool connected = kind == static_cast<int>(FriendListKind::Connected);
          if (kind == static_cast<int>(FriendListKind::Search))
            continue;  // ((02.02) asked once: Search)
          const bool codes = need_codes && kind == static_cast<int>(FriendListKind::Friends);  // (02.15)
          if (connected ? !want_connected :
                          !want_lists && kind != static_cast<int>(FriendListKind::Invites) && !codes)
            continue;
          if (std::any_of(L.waiting.begin(), L.waiting.end(), [&](const Ask& a) { return a.kind == kind; }))
            continue;
          Ask a = ListAsk(key, kind, 0);
          SendAsk(a);
          L.waiting.push_back(a);
        }
      }
      // A list's next page, once its page before came.
      for (int kind = 0; kind < KINDS; kind++)
      {
        const int have = static_cast<int>((L.building[kind].size() + NetProto::FRIENDS_PER_PAGE - 1) /
                                          NetProto::FRIENDS_PER_PAGE);
        if (L.pages[kind] > 1 && have < L.pages[kind] &&
            !std::any_of(L.waiting.begin(), L.waiting.end(), [&](const Ask& a) { return a.kind == kind; }) &&
            have * NetProto::FRIENDS_PER_PAGE == static_cast<int>(L.building[kind].size()))
        {
          Ask a = ListAsk(key, kind, have);
          SendAsk(a);
          L.waiting.push_back(a);
        }
      }
      // Questions without their answer: again, three times; an action's then said unanswered.
      for (auto it = L.waiting.begin(); it != L.waiting.end();)
      {
        if (now - it->sent < ANSWER_AGAIN)
        {
          ++it;
          continue;
        }
        if (it->tries < 3)
        {
          SendAsk(*it);
          ++it;
          continue;
        }
        if (it->act)
        {
          Result res;
          res.action = it->action;
          res.code = it->code;
          res.answered = false;
          std::lock_guard lock(s.mutex);
          s.results.push_back(res);
        }
        it = L.waiting.erase(it);
      }
    }
    pollfd p;
    p.fd = L.fd;
    p.events = POLLIN;
    p.revents = 0;
    poll(&p, 1, 200);
    Receive();
  }
  return nullptr;
}

Ask ActAsk(FriendAction action, const std::string& code)
{
  Ask a;
  a.act = true;
  a.action = action;
  a.code = code;
  a.nonce = RandomNumber();
  return a;
}

void Queue(Ask a, const std::function<void(Writer&)>& more)
{
  uint8_t buf[256];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendAct);
  const uint8_t no_cookie[NetProto::COOKIE_SIZE] = {};
  w.Bytes(no_cookie, NetProto::COOKIE_SIZE);  // (the cookie put in when sent: SendAsk)
  w.U32(a.nonce);
  {
    std::lock_guard lock(s.mutex);
    w.Bytes(s.key, NetProto::WORLD_KEY_SIZE);
  }
  w.U8(static_cast<uint8_t>(a.action));
  w.Str(a.code, NetProto::PLAYER_CODE_SIZE);
  if (more)
    more(w);
  if (!w.Ok())
    return;
  a.packet.assign(buf, buf + w.Size());
  std::lock_guard lock(s.mutex);
  s.todo.push_back(std::move(a));
}
}  // namespace

std::vector<Chat> Chats()
{
  std::lock_guard lock(s.mutex);
  LoadChatsLocked();
  std::vector<Chat> out;
  for (const auto& [code, kept] : s.chats)
  {
    if (kept.lines.empty())
      continue;
    Chat c;
    c.code = code;
    c.nick = kept.nick.empty() ? code : kept.nick;
    c.last = kept.lines.back().text;
    c.last_mine = kept.lines.back().mine;
    c.last_time = kept.lines.back().time;
    const auto read = s.chat_read.find(code);
    const int64_t since = read == s.chat_read.end() ? 0 : read->second;
    for (const ChatLine& l : kept.lines)
      c.unread += !l.mine && l.time > since ? 1 : 0;
    out.push_back(std::move(c));
  }
  std::stable_sort(out.begin(), out.end(), [](const Chat& a, const Chat& b) { return a.last_time > b.last_time; });
  return out;
}

std::vector<ChatLine> ChatLines(const std::string& code)
{
  std::lock_guard lock(s.mutex);
  LoadChatsLocked();
  const auto it = s.chats.find(ChatName(code));
  return it == s.chats.end() ? std::vector<ChatLine>() : std::vector<ChatLine>(it->second.lines.begin(), it->second.lines.end());
}

int ChatsUnread()
{
  int unread = 0;
  for (const Chat& c : Chats())
    unread += c.unread;
  return unread;
}

void ChatShown(const std::string& code)
{
  std::lock_guard lock(s.mutex);
  LoadChatsLocked();
  const std::string name = ChatName(code);
  const auto it = s.chats.find(name);
  if (it == s.chats.end() || it->second.lines.empty())
    return;
  const int64_t newest = it->second.lines.back().time;
  int64_t& read = s.chat_read[name];
  if (read >= newest)
    return;
  read = newest;
  MakeDirs(s.chats_dir);
  SaveChatReadLocked();
}

bool DeleteChat(const std::string& code)
{
  std::lock_guard lock(s.mutex);
  LoadChatsLocked();
  const std::string name = ChatName(code);
  if (name.empty())
    return false;
  const std::string path = s.chats_dir + "/" + name + ".txt";
  const bool there = FileExists(path);
  if (there && std::remove(path.c_str()) != 0)
  {
    LogLine("friends: chats: a chat couldn't be deleted");
    return false;
  }
  s.chats.erase(name);
  if (s.chat_read.erase(name) > 0)
    SaveChatReadLocked();
  s.view.serial++;
  LogLine("friends: chats: a chat deleted");
  return true;
}

void Start(const std::string& data_dir)
{
  {
    std::lock_guard lock(s.mutex);
    if (s.started)
      return;
    s.started = true;
    s.started_at = Now();
    s.view.started = true;
    s.data_dir = data_dir;
    if (FILE* f = std::fopen(IniPath().c_str(), "rb"))
    {
      char line[256];
      while (std::fgets(line, sizeof(line), f))
      {
        const std::string text = Trim(line);
        if (text.rfind("show_status=", 0) == 0)
          s.show_status = text.substr(12) != "0";
        else if (text.rfind("show_connected=", 0) == 0)
          s.show_connected = text.substr(15) != "0";
      }
      std::fclose(f);
    }
    LogF("friends: on (my status shown to my friends: %s; in Connected: %s)", s.show_status ? "yes" : "no",
         s.show_connected ? "yes" : "no");
  }
  pthread_t thread;
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 256 * 1024);
  pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
  if (pthread_create(&thread, &attr, &Thread, nullptr) != 0)
    LogLine("friends: the thread couldn't start");
  pthread_attr_destroy(&attr);
}

void SetIdentity(const std::string& chat_key_hex, const std::string& nick, bool show_country)
{
  uint8_t key[NetProto::WORLD_KEY_SIZE];
  bool ok = chat_key_hex.size() == NetProto::WORLD_KEY_SIZE * 2;
  for (size_t i = 0; ok && i < NetProto::WORLD_KEY_SIZE; i++)
  {
    char* end = nullptr;
    const std::string two = chat_key_hex.substr(i * 2, 2);
    key[i] = static_cast<uint8_t>(std::strtoul(two.c_str(), &end, 16));
    ok = end && *end == '\0';
  }
  std::lock_guard lock(s.mutex);
  if (!ok)
    return;
  const bool same = s.has_key && std::memcmp(s.key, key, sizeof(key)) == 0 && s.nick == nick &&
                    s.show_country == show_country;
  if (same)
    return;
  std::memcpy(s.key, key, sizeof(key));
  s.has_key = true;
  s.nick = nick;
  s.show_country = show_country;
  s.changed = true;
}

void SetActivity(FriendActivity activity, const std::string& console, const std::string& game)
{
  std::lock_guard lock(s.mutex);
  if (s.activity == activity && s.console == console && s.game == game)
    return;
  s.activity = activity;
  s.console = console;
  s.game = game;
  s.changed = true;
}

bool ShowStatus()
{
  std::lock_guard lock(s.mutex);
  return s.show_status;
}

void SetShowStatus(bool on)
{
  std::lock_guard lock(s.mutex);
  s.show_status = on;
  s.changed = true;
  SaveLocked();
  LogF("friends: my status shown to my friends: %s", on ? "yes" : "no");
}

bool ShowConnected()
{
  std::lock_guard lock(s.mutex);
  return s.show_connected;
}

void SetShowConnected(bool on)
{
  std::lock_guard lock(s.mutex);
  s.show_connected = on;
  s.changed = true;
  SaveLocked();
  LogF("friends: I appear in Connected: %s", on ? "yes" : "no");
}

bool IsFriend(const std::string& code)
{
  if (code.empty())
    return false;
  std::lock_guard lock(s.mutex);
  const auto& list = s.view.lists[static_cast<int>(FriendListKind::Friends)];
  return std::any_of(list.begin(), list.end(), [&](const FriendEntry& e) { return e.code == code; });
}

View GetView()
{
  std::lock_guard lock(s.mutex);
  View v = s.view;
  v.up_for = s.started ? Now() - s.started_at : 0.0;
  return v;
}

void WantLists(bool on)
{
  std::lock_guard lock(s.mutex);
  if (on && !s.want_lists)
    s.lists_now = true;
  s.want_lists = on;
}

void WantConnected(bool on)
{
  std::lock_guard lock(s.mutex);
  if (on && !s.want_connected)
    s.lists_now = true;
  s.want_connected = on;
}

void Act(FriendAction action, const std::string& code)
{
  Queue(ActAsk(action, code), nullptr);
}

void Invite(const std::string& code, const std::string& room, const std::string& console, const std::string& game)
{
  Queue(ActAsk(FriendAction::Invite, code), [&](Writer& w) {
    w.Str(room, NetProto::CODE_LENGTH);
    w.Str(console, NetProto::MAX_CONSOLE);
    w.Str(game, NetProto::MAX_TOP_TITLE);
  });
}

void AnswerInvite(uint32_t id, const std::string& code, bool yes)
{
  Queue(ActAsk(FriendAction::InviteAnswer, code), [&](Writer& w) {
    w.U32(id);
    w.U8(yes ? 1 : 0);
  });
}

void Search(const std::string& words)
{
  std::string query = Trim(words);
  if (query.size() > NetProto::MAX_NICK)
    query.resize(NetProto::MAX_NICK);
  Ask a;
  a.nonce = RandomNumber();
  a.kind = static_cast<int>(FriendListKind::Search);
  uint8_t buf[128];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendList);
  const uint8_t no_cookie[NetProto::COOKIE_SIZE] = {};
  w.Bytes(no_cookie, NetProto::COOKIE_SIZE);  // (the cookie put in when sent: SendAsk)
  w.U32(a.nonce);
  std::lock_guard lock(s.mutex);
  w.Bytes(s.key, NetProto::WORLD_KEY_SIZE);
  w.U8(static_cast<uint8_t>(a.kind));
  w.U8(0);  // (its page: one)
  w.U8(0);  // (no FRIEND_LIST_* flags)
  w.Str(query, NetProto::MAX_NICK);
  if (!w.Ok() || !s.has_key)
    return;
  a.packet.assign(buf, buf + w.Size());
  s.view.search = query;
  s.view.lists[a.kind].clear();
  s.view.listed[a.kind] = false;
  s.view.serial++;
  s.todo.push_back(std::move(a));
  LogLine("friends: a search of players by nickname");
}

void SendMessage(const std::string& code, const std::string& nick, const std::string& text)
{
  std::string words = NetProto::CleanText(text, NetProto::MAX_FRIEND_MESSAGE, "");
  if (words.empty())
    return;
  Queue(ActAsk(FriendAction::Message, code), [&](Writer& w) { w.Str(words, NetProto::MAX_FRIEND_MESSAGE); });
  std::lock_guard lock(s.mutex);
  Message m;
  m.code = code;
  m.nick = nick;
  m.text = words;
  m.mine = true;
  m.at = Now();
  s.view.messages.insert(s.view.messages.begin(), m);
  if (s.view.messages.size() > MESSAGES_KEPT)
    s.view.messages.resize(MESSAGES_KEPT);
  s.view.serial++;
  KeepChatLocked(code, nick, words, true);  // ((02.04) kept with its chat)
}

std::vector<Result> TakeResults()
{
  std::lock_guard lock(s.mutex);
  std::vector<Result> out;
  out.swap(s.results);
  return out;
}

std::vector<Notice> TakeNotices()
{
  std::lock_guard lock(s.mutex);
  std::vector<Notice> out;
  out.swap(s.notices);
  return out;
}

double Seconds()
{
  return Now();
}

uint32_t LastInvite(Notice* out)
{
  std::lock_guard lock(s.mutex);
  if (out)
    *out = s.last_invite;
  return s.last_invite_serial;
}
}  // namespace Friends
