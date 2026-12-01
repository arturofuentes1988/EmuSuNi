// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).

// emusuni-netd's friends (01.92, the owner: "crear un sistema de amigos, enviar solicitudes de amistad a los que voy
// jugando en línea y poder desafiarlos o invitarlos a jugar, que diga si está online o no"): src/NetplayProtocol.h's
// FriendPing, FriendList, FriendAct and FriendPush. Part of emusuni-netd.cpp (included after the ELO ranking).
//
// A player is its code (the chat's: an HMAC of its chat key), never an address. The main server with --stats-dir
// (stats.db) keeps:
//  - friend_pair: a row each way for two friends (a, b), since when;
//  - friend_request: a request (src -> dst) waiting FRIEND_REQUEST_DAYS days, or declined (kept FRIEND_DECLINED_DAYS:
//    not sent again meanwhile);
//  - friend_recent: each match's other players (a played with b), FRIEND_RECENT_DAYS days, FRIEND_RECENT_MOST each;
//  - players (the players' ranking's): each code's last nickname and country (only when it shows it).
// In memory only: each code's presence (its last ping: when, what it does, the address its news go to - never written
// anywhere) and the invitations to rooms (FRIEND_INVITE_SECONDS).

struct FriendPresence
{
  sockaddr_in addr{};
  double at = -1e9, saved_at = -1e9;
  uint32_t token = 0;
  uint8_t flags = 0, activity = 0;
  std::string nick, country, console, game;
};
std::unordered_map<std::string, FriendPresence> s_presence;  // by code
struct FriendInvite
{
  uint32_t id = 0;
  std::string from, to, room, console, game;
  double at = 0.0;
};
std::vector<FriendInvite> s_invites;
uint32_t s_invite_next = 1;
std::unordered_map<std::string, uint32_t> s_friend_news;  // by code: one more each time its lists change

bool FriendTables()
{
  static bool made = false;
  if (!s_stats.on || !s_stats.db)
    return false;
  if (!made)
  {
    StoreExec(s_stats.db,
              "CREATE TABLE IF NOT EXISTS friend_pair(a TEXT, b TEXT, since INT, PRIMARY KEY(a, b)) WITHOUT ROWID;"
              "CREATE TABLE IF NOT EXISTS friend_request(src TEXT, dst TEXT, at INT, declined INT,"
              " PRIMARY KEY(src, dst)) WITHOUT ROWID;"
              "CREATE INDEX IF NOT EXISTS friend_request_dst ON friend_request(dst);"
              "CREATE TABLE IF NOT EXISTS friend_recent(a TEXT, b TEXT, at INT, console TEXT, game TEXT,"
              " PRIMARY KEY(a, b)) WITHOUT ROWID;");
    made = true;
  }
  return true;
}

// In Connected (every player online now): a ping lately, and it appears there.
bool InConnected(const std::string& code)
{
  const auto it = s_presence.find(code);
  return it != s_presence.end() && Now() - it->second.at <= FRIEND_ONLINE_SECONDS &&
         (it->second.flags & FRIEND_SHOW_CONNECTED);
}

// A player as we are to it: 1 friends, 2 our request waiting, 3 its request to us, 0 none.
uint8_t Relation(const std::string& me, const std::string& other);

// Online for its friends: a ping lately, and it shows it.
bool FriendOnline(const std::string& code, const FriendPresence** out = nullptr)
{
  const auto it = s_presence.find(code);
  if (it == s_presence.end() || Now() - it->second.at > FRIEND_ONLINE_SECONDS ||
      !(it->second.flags & FRIEND_SHOW_STATUS))
    return false;
  if (out)
    *out = &it->second;
  return true;
}

bool AreFriends(const std::string& a, const std::string& b)
{
  Stmt q(s_stats.db, "SELECT 1 FROM friend_pair WHERE a = ? AND b = ?");
  q.Text(1, a).Text(2, b);
  return q.Row();
}

int64_t FriendCount(const std::string& code)
{
  Stmt q(s_stats.db, "SELECT COUNT(*) FROM friend_pair WHERE a = ?");
  q.Text(1, code);
  return q.Row() ? q.ColInt(0) : 0;
}

std::vector<std::string> FriendsOf(const std::string& code)
{
  std::vector<std::string> out;
  Stmt q(s_stats.db, "SELECT b FROM friend_pair WHERE a = ?");
  q.Text(1, code);
  while (q.Row())
    out.push_back(q.ColText(0));
  return out;
}

// A code's nickname and country as the friends see it (its presence's, else the last kept), and whether the server
// knows it at all.
bool FriendWho(const std::string& code, std::string* nick, std::string* country, int64_t* last_seen = nullptr)
{
  const auto it = s_presence.find(code);
  Stmt q(s_stats.db, "SELECT nick, country, last_seen FROM players WHERE code = ?");
  q.Text(1, code);
  const bool kept = q.Row();
  if (it != s_presence.end())
  {
    *nick = it->second.nick;
    *country = it->second.country;
  }
  else if (kept)
  {
    *nick = CleanNick(q.ColText(0));
    *country = CleanCountry(q.ColText(1));
  }
  if (last_seen)
    *last_seen = kept ? q.ColInt(2) : 0;
  return kept || it != s_presence.end();
}

void FriendNews(const std::string& code)
{
  s_friend_news[code]++;
}

// The news to a code online (its last ping's address, with that ping's token): nothing when it isn't.
void FriendPushTo(const std::string& to, FriendPushKind kind, const std::string& about, const FriendInvite* invite,
                  bool answer = false, const std::string& text = std::string())
{
  const auto it = s_presence.find(to);
  if (it == s_presence.end() || Now() - it->second.at > FRIEND_ONLINE_SECONDS)
    return;
  std::string nick, country;
  FriendWho(about, &nick, &country);
  uint8_t buf[256];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendPush);
  w.U32(it->second.token);
  w.U8(static_cast<uint8_t>(kind));
  w.Str(about, PLAYER_CODE_SIZE);
  w.Str(nick, MAX_NICK);
  w.Str(country, COUNTRY_SIZE);
  if (kind == FriendPushKind::Invite && invite)
  {
    w.U32(invite->id);
    w.Str(invite->room, CODE_LENGTH);
    w.Str(invite->console, MAX_CONSOLE);
    w.Str(invite->game, MAX_TOP_TITLE);
    w.U16(static_cast<uint16_t>(std::max(0.0, FRIEND_INVITE_SECONDS - (Now() - invite->at))));
  }
  else if (kind == FriendPushKind::Answered)
    w.U8(answer ? 1 : 0);
  else if (kind == FriendPushKind::Message)
    w.Str(text, MAX_FRIEND_MESSAGE);  // ((02.02) a friend's message: kept nowhere)
  if (w.Ok())
    Send(it->second.addr, buf, w.Size());
}

// (A match's start - OnLock -: each player with a code played with each other one.)
void FriendsPlayed(const Room& room)
{
  if (!FriendTables())
    return;
  std::vector<std::string> codes;
  for (const Slot& s : room.members)
  {
    if (s.used && !s.friend_code.empty() &&
        std::find(codes.begin(), codes.end(), s.friend_code) == codes.end())
      codes.push_back(s.friend_code);
  }
  if (codes.size() < 2)
    return;
  const bool together = room.game.console == TOGETHER;
  const std::string console = Token(together ? room.chosen.substr(0, room.chosen.find('.')) : room.game.console,
                                    MAX_CONSOLE);
  const std::string game = together ? std::string() : CleanText(room.game.title, MAX_TOP_TITLE, "");
  const int64_t wall = WallNow();
  Stmt up(s_stats.db, "INSERT OR REPLACE INTO friend_recent(a, b, at, console, game) VALUES (?, ?, ?, ?, ?)");
  Stmt trim(s_stats.db, "DELETE FROM friend_recent WHERE a = ? AND b NOT IN (SELECT b FROM friend_recent WHERE a = ?"
                        " ORDER BY at DESC LIMIT ?)");
  for (const std::string& a : codes)
  {
    for (const std::string& b : codes)
    {
      if (a != b)
        up.Text(1, a).Text(2, b).Int(3, wall).Text(4, console).Text(5, game).Run();
    }
    trim.Text(1, a).Text(2, a).Int(3, FRIEND_RECENT_MOST).Run();
    FriendNews(a);
  }
}

void FriendsHousekeeping()
{
  const double now = Now();
  s_invites.erase(std::remove_if(s_invites.begin(), s_invites.end(),
                                 [&](const FriendInvite& i) { return now - i.at > FRIEND_INVITE_SECONDS; }),
                  s_invites.end());
  for (auto it = s_presence.begin(); it != s_presence.end();)
    it = now - it->second.at > 600.0 ? s_presence.erase(it) : std::next(it);
  static double last_prune = -1e9;
  if (now - last_prune < 3600.0 || !FriendTables())
    return;
  last_prune = now;
  const int64_t wall = WallNow();
  Stmt a(s_stats.db, "DELETE FROM friend_recent WHERE at < ?");
  a.Int(1, wall - int64_t{FRIEND_RECENT_DAYS} * 86400).Run();
  Stmt b(s_stats.db, "DELETE FROM friend_request WHERE (declined = 0 AND at < ?) OR (declined = 1 AND at < ?)");
  b.Int(1, wall - int64_t{FRIEND_REQUEST_DAYS} * 86400).Int(2, wall - int64_t{FRIEND_DECLINED_DAYS} * 86400).Run();
}

// ---- FriendPing ----
void OnFriendPing(Reader& r, const sockaddr_in& from, size_t size, AddressState& state)
{
  // (Padded to FRIEND_PING_SIZE: its answer is never bigger - no cookie needed.)
  if (size < FRIEND_PING_SIZE)
    return;
  const uint8_t version = r.U8();
  const uint32_t nonce = r.U32();
  const uint8_t* key = r.Bytes(WORLD_KEY_SIZE);
  const uint32_t token = r.U32();
  const uint8_t flags = r.U8();
  const std::string nick = CleanNick(r.Str(MAX_NICK));
  const uint8_t activity = r.U8();
  const std::string console = Token(r.Str(MAX_CONSOLE), MAX_CONSOLE);
  const std::string game = CleanText(r.Str(MAX_TOP_TITLE), MAX_TOP_TITLE, "");
  if (!r.Ok() || !key || version < FRIENDS_VERSION || !state.friend_pings.Take(Now(), 1.0, 6.0) || !FriendTables())
    return;
  const std::string code = ChatCode(key);
  FriendPresence& p = s_presence[code];
  const bool fresh = Now() - p.at > FRIEND_ONLINE_SECONDS;
  p.addr = from;
  p.at = Now();
  p.token = token;
  p.flags = flags;
  p.activity = activity <= static_cast<uint8_t>(FriendActivity::Watching) ? activity : 0;
  bool nick_taken = false;  // ((02.15) another code keeps it: shown marked, its app told - the pong's tail)
  p.nick = ShownNick(code, nick, &nick_taken);
  p.country = (flags & FRIEND_NO_COUNTRY) ? std::string() : CountryOf(ntohl(from.sin_addr.s_addr));
  p.console = console;
  p.game = game;
  // (Its nickname and country kept - the friends' lists when it's away -, every 10 minutes at most.)
  if (Now() - p.saved_at > 600.0)
  {
    p.saved_at = Now();
    Stmt c(s_stats.db, "INSERT OR REPLACE INTO players(code, nick, country, last_seen) VALUES (?, ?, ?, ?)");
    c.Text(1, code).Text(2, p.nick).Text(3, p.country).Int(4, WallNow()).Run();
  }
  if (fresh)
  {
    for (const std::string& f : FriendsOf(code))
      FriendNews(f);  // (its friends' lists: online now)
  }
  const std::vector<std::string> friends = FriendsOf(code);
  int online = 0;
  for (const std::string& f : friends)
    online += FriendOnline(f) ? 1 : 0;
  int64_t incoming = 0;
  {
    Stmt q(s_stats.db, "SELECT COUNT(*) FROM friend_request WHERE dst = ? AND declined = 0");
    q.Text(1, code);
    incoming = q.Row() ? q.ColInt(0) : 0;
  }
  int invites = 0;
  for (const FriendInvite& i : s_invites)
    invites += i.to == code && Now() - i.at <= FRIEND_INVITE_SECONDS ? 1 : 0;
  uint8_t buf[96];  // (never bigger than the ping: FRIEND_PING_SIZE)
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendPong);
  w.U32(nonce);
  w.Str(code, PLAYER_CODE_SIZE);
  w.U8(static_cast<uint8_t>(std::min<size_t>(friends.size(), 255)));
  w.U8(static_cast<uint8_t>(std::min(online, 255)));
  w.U8(static_cast<uint8_t>(std::min<int64_t>(incoming, 255)));
  w.U8(static_cast<uint8_t>(std::min(invites, 255)));
  w.U32(s_friend_news[code]);
  // ((02.15) Its nickname as the others see it, taken or not - an app before it reads no further.)
  w.U8(PONG_NICK);
  w.U8(nick_taken ? NICK_TAKEN : 0);
  w.Str(p.nick, MAX_NICK);
  if (w.Ok())
    Send(from, buf, w.Size());
}

// ---- FriendList ----
void OnFriendList(Reader& r, const sockaddr_in& from, size_t size, AddressState& state)
{
  uint32_t nonce = 0;
  if (!CheckCookie(r, from, size, &nonce))
    return;
  const uint8_t* key = r.Bytes(WORLD_KEY_SIZE);
  const uint8_t kind_byte = r.U8();
  const int page = r.U8();
  const uint8_t list_flags = r.Left() > 0 ? r.U8() : 0;  // ((01.99) an app before it says none)
  // ((02.02) The search: what it looks for, after the flags.)
  const std::string query = kind_byte == static_cast<uint8_t>(FriendListKind::Search) && r.Left() > 0 ?
                                CleanText(r.Str(MAX_NICK), MAX_NICK, "") : std::string();
  if (!r.Ok() || !key || kind_byte > static_cast<uint8_t>(FriendListKind::Search) ||
      !state.friends.Take(Now(), 5.0, 40.0) || !FriendTables())
    return;
  const FriendListKind kind = static_cast<FriendListKind>(kind_byte);
  const bool older = kind == FriendListKind::Connected && (list_flags & FRIEND_LIST_OLDER);
  uint16_t older_more = FRIEND_OLDER_UNKNOWN;
  const std::string code = ChatCode(key);
  const int64_t wall = WallNow();
  const double now = Now();
  std::vector<FriendEntry> all;
  auto who = [&](FriendEntry& e, int64_t* last_seen = nullptr) { FriendWho(e.code, &e.nick, &e.country, last_seen); };
  switch (kind)
  {
  case FriendListKind::Friends:
  {
    for (const std::string& f : FriendsOf(code))
    {
      FriendEntry e;
      e.code = f;
      int64_t last_seen = 0;
      who(e, &last_seen);
      const FriendPresence* p = nullptr;
      e.online = FriendOnline(f, &p);
      if (e.online)
      {
        e.activity = p->activity;
        e.console = p->console;
        e.game = p->game;
      }
      else
      {
        // (Its last ping when the server saw it this run and it shows it; else the last kept.)
        const auto it = s_presence.find(f);
        if (it != s_presence.end() && (it->second.flags & FRIEND_SHOW_STATUS))
          e.seconds = static_cast<uint32_t>(std::max(0.0, now - it->second.at));
        else
          e.seconds = last_seen > 0 ? static_cast<uint32_t>(std::max<int64_t>(0, wall - last_seen)) : 0xFFFFFFFF;
      }
      all.push_back(std::move(e));
    }
    std::stable_sort(all.begin(), all.end(), [](const FriendEntry& a, const FriendEntry& b) {
      if (a.online != b.online)
        return a.online;
      return a.nick < b.nick;
    });
    break;
  }
  case FriendListKind::Incoming:
  case FriendListKind::Outgoing:
  {
    const bool in = kind == FriendListKind::Incoming;
    Stmt q(s_stats.db, in ? "SELECT src, at FROM friend_request WHERE dst = ? AND declined = 0 ORDER BY at DESC" :
                            "SELECT dst, at FROM friend_request WHERE src = ? AND declined = 0 ORDER BY at DESC");
    q.Text(1, code);
    while (q.Row())
    {
      FriendEntry e;
      e.code = q.ColText(0);
      e.seconds = static_cast<uint32_t>(std::max<int64_t>(0, wall - q.ColInt(1)));
      all.push_back(std::move(e));
    }
    for (FriendEntry& e : all)
      who(e);
    break;
  }
  case FriendListKind::Connected:
  {
    // (Those in a room first - an invitation is near -, then those playing alone, online, watching, at the menu; by
    // nickname. Their nickname and what they play only: no country here.)
    for (const auto& [other, p] : s_presence)
    {
      if (other == code || now - p.at > FRIEND_ONLINE_SECONDS || !(p.flags & FRIEND_SHOW_CONNECTED))
        continue;
      FriendEntry e;
      e.code = other;
      e.nick = p.nick;
      e.online = true;
      e.activity = p.activity;
      e.console = p.console;
      e.game = p.game;
      all.push_back(std::move(e));
    }
    static const int ORDER[] = {4, 0, 1, 2, 3};  // (by FriendActivity: Menu, Room, Playing, Online, Watching)
    std::sort(all.begin(), all.end(), [](const FriendEntry& a, const FriendEntry& b) {
      const int ka = ORDER[std::min<int>(a.activity, 4)], kb = ORDER[std::min<int>(b.activity, 4)];
      return ka != kb ? ka < kb : a.nick != b.nick ? a.nick < b.nick : a.code < b.code;
    });
    if (all.size() > static_cast<size_t>(FRIEND_CONNECTED_MOST))
      all.resize(FRIEND_CONNECTED_MOST);
    for (FriendEntry& e : all)
      e.relation = Relation(code, e.code);
    if (!older)
      break;
    // ((01.99, the owner's 01.98: "no veo a ninguno siendo que hay salas abiertas") The players of the versions without
    // the friends, after the others: the rooms' hosts - their nickname and game, as the rooms' list shows them -, no
    // code (nothing reaches them); then how many more of those versions are online (the statistics' heartbeats, by
    // install: an estimate - a host with its statistics on is in both).)
    std::vector<FriendEntry> hosts;
    for (const auto& [room_code, room] : s_rooms)
    {
      const Slot& host = room.members[0];
      if (!host.used || HasFriends(host.info.app_version) || host.friend_code == code)
        continue;
      const bool together = room.game.console == TOGETHER;
      FriendEntry e;
      e.nick = host.info.nick;
      e.online = true;
      e.activity = static_cast<uint8_t>(room.locked ? FriendActivity::Online : FriendActivity::Room);
      e.console = together ? std::string() : room.game.console;
      e.game = together ? std::string() : room.game.title.substr(0, MAX_TOP_TITLE);
      e.relation = FRIEND_RELATION_OLDER;
      e.version = host.info.app_version.empty() ? "?" : host.info.app_version;
      hosts.push_back(std::move(e));
    }
    std::sort(hosts.begin(), hosts.end(), [](const FriendEntry& a, const FriendEntry& b) {
      return a.activity != b.activity ? a.activity < b.activity : a.nick < b.nick;
    });
    const size_t older_hosts = hosts.size();
    for (FriendEntry& e : hosts)
    {
      if (all.size() >= static_cast<size_t>(FRIEND_CONNECTED_MOST))
        break;
      all.push_back(std::move(e));
    }
    if (s_stats.on)
    {
      size_t older_online = 0;
      for (const auto& [install, live] : s_stats.live)
        older_online += HasFriends(live.version) ? 0 : 1;
      older_more = static_cast<uint16_t>(std::min<size_t>(older_online > older_hosts ? older_online - older_hosts : 0,
                                                          FRIEND_OLDER_UNKNOWN - 1));
    }
    break;
  }
  case FriendListKind::Recent:
  {
    Stmt q(s_stats.db, "SELECT b, at, console, game FROM friend_recent WHERE a = ? ORDER BY at DESC LIMIT ?");
    q.Text(1, code).Int(2, FRIEND_RECENT_MOST);
    while (q.Row())
    {
      FriendEntry e;
      e.code = q.ColText(0);
      e.seconds = static_cast<uint32_t>(std::max<int64_t>(0, wall - q.ColInt(1)));
      e.console = q.ColText(2);
      e.game = q.ColText(3);
      all.push_back(std::move(e));
    }
    for (FriendEntry& e : all)
    {
      who(e);
      e.relation = Relation(code, e.code);
    }
    break;
  }
  case FriendListKind::Search:
  {
    // ((02.02, the owner: "un buscador de usuarios para agregar a amigos") The players whose nickname has those letters
    // (any case), among those who show themselves: online in Connected, or in the players' ranking (its public
    // page shows them) - online first, then the exact name, then by nickname; FRIEND_SEARCH_MOST, one page.)
    std::string want;
    for (const char c : query)
      want += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    while (!want.empty() && want.back() == ' ')
      want.pop_back();
    if (want.size() < FRIEND_SEARCH_MIN)
      break;
    const auto has = [&](const std::string& nick) {
      std::string low;
      for (const char c : nick)
        low += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      return low.find(want) != std::string::npos;
    };
    std::set<std::string> seen;
    for (const auto& [other, p] : s_presence)
    {
      if (other == code || !InConnected(other) || !has(p.nick))
        continue;
      FriendEntry e;
      e.code = other;
      e.nick = p.nick;
      e.online = true;
      e.activity = p.activity;
      e.console = p.console;
      e.game = p.game;
      all.push_back(std::move(e));
      seen.insert(other);
    }
    std::string like = "%";
    for (const char c : want)
      like += c == '%' || c == '_' || c == '\\' ? std::string("\\") + c : std::string(1, c);
    like += "%";
    Stmt q(s_stats.db, "SELECT code, nick FROM players WHERE nick LIKE ? ESCAPE '\\' ORDER BY last_seen DESC LIMIT 60");
    q.Text(1, like);
    while (q.Row())
    {
      const std::string other = q.ColText(0);
      if (other == code || seen.count(other) || !IsPlayerCode(other))
        continue;
      FriendEntry e;
      e.code = other;
      e.nick = q.ColText(1);
      all.push_back(std::move(e));
      seen.insert(other);
    }
    std::sort(all.begin(), all.end(), [&](const FriendEntry& a, const FriendEntry& b) {
      std::string la, lb;
      for (const char c : a.nick)
        la += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      for (const char c : b.nick)
        lb += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (a.online != b.online)
        return a.online;
      if ((la == want) != (lb == want))
        return la == want;
      return la != lb ? la < lb : a.code < b.code;
    });
    if (all.size() > static_cast<size_t>(FRIEND_SEARCH_MOST))
      all.resize(FRIEND_SEARCH_MOST);
    for (FriendEntry& e : all)
    {
      e.relation = Relation(code, e.code);
      e.country.clear();  // (never in a search)
    }
    break;
  }
  case FriendListKind::Invites:
  {
    for (const FriendInvite& i : s_invites)
    {
      if (i.to != code || now - i.at > FRIEND_INVITE_SECONDS)
        continue;
      FriendEntry e;
      e.code = i.from;
      who(e);
      e.id = i.id;
      e.room = i.room;
      e.console = i.console;
      e.game = i.game;
      e.left = static_cast<uint16_t>(std::max(0.0, FRIEND_INVITE_SECONDS - (now - i.at)));
      all.push_back(std::move(e));
    }
    break;
  }
  }
  const int pages = std::max(1, static_cast<int>((all.size() + FRIENDS_PER_PAGE - 1) / FRIENDS_PER_PAGE));
  uint8_t buf[MAX_PACKET];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendListAnswer);
  w.U32(nonce);
  w.U8(older ? static_cast<uint8_t>(kind_byte | FRIEND_KIND_OLDER) : kind_byte);
  w.U8(static_cast<uint8_t>(std::min(page, pages - 1)));
  w.U8(static_cast<uint8_t>(pages));
  const size_t count_at = w.Size();
  w.U8(0);
  int n = 0;
  for (size_t i = static_cast<size_t>(page) * FRIENDS_PER_PAGE; i < all.size() && n < FRIENDS_PER_PAGE; i++)
  {
    uint8_t one[256];
    Writer o(one, sizeof(one));
    WriteFriendEntry(o, kind, all[i], older);
    if (!o.Ok() || w.Size() + o.Size() + (older ? 2 : 0) > MAX_PACKET)
      break;
    w.Bytes(one, o.Size());
    n++;
  }
  buf[count_at] = static_cast<uint8_t>(n);
  if (older)
    w.U16(older_more);  // ((01.99) after the entries)
  if (w.Ok())
    Send(from, buf, w.Size());
}

uint8_t Relation(const std::string& me, const std::string& other)
{
  if (AreFriends(me, other))
    return 1;
  Stmt mine(s_stats.db, "SELECT 1 FROM friend_request WHERE src = ? AND dst = ? AND declined = 0");
  mine.Text(1, me).Text(2, other);
  if (mine.Row())
    return 2;
  Stmt theirs(s_stats.db, "SELECT 1 FROM friend_request WHERE src = ? AND dst = ? AND declined = 0");
  theirs.Text(1, other).Text(2, me);
  return theirs.Row() ? 3 : 0;
}

// ---- FriendAct ----
FriendResult FriendRequest(const std::string& me, const std::string& other)
{
  if (me == other)
    return FriendResult::Self;
  std::string nick, country;
  if (!FriendWho(other, &nick, &country))
    return FriendResult::Unknown;
  if (AreFriends(me, other))
    return FriendResult::Already;
  if (FriendCount(me) >= FRIENDS_MOST || FriendCount(other) >= FRIENDS_MOST)
    return FriendResult::TooMany;
  const int64_t wall = WallNow();
  {
    // (Its request to us there already: both friends now.)
    Stmt theirs(s_stats.db, "SELECT 1 FROM friend_request WHERE src = ? AND dst = ? AND declined = 0");
    theirs.Text(1, other).Text(2, me);
    if (theirs.Row())
    {
      Stmt pair(s_stats.db, "INSERT OR REPLACE INTO friend_pair(a, b, since) VALUES (?, ?, ?)");
      pair.Text(1, me).Text(2, other).Int(3, wall).Run();
      pair.Text(1, other).Text(2, me).Int(3, wall).Run();
      Stmt gone(s_stats.db, "DELETE FROM friend_request WHERE (src = ? AND dst = ?) OR (src = ? AND dst = ?)");
      gone.Text(1, me).Text(2, other).Text(3, other).Text(4, me).Run();
      FriendNews(me);
      FriendNews(other);
      FriendPushTo(other, FriendPushKind::Accepted, me, nullptr);
      return FriendResult::Done;
    }
  }
  {
    Stmt mine(s_stats.db, "SELECT declined, at FROM friend_request WHERE src = ? AND dst = ?");
    mine.Text(1, me).Text(2, other);
    if (mine.Row())
    {
      if (mine.ColInt(0) == 0)
        return FriendResult::Already;
      if (wall - mine.ColInt(1) < int64_t{FRIEND_DECLINED_DAYS} * 86400)
        return FriendResult::Declined;
    }
  }
  {
    Stmt n(s_stats.db, "SELECT COUNT(*) FROM friend_request WHERE src = ? AND declined = 0");
    n.Text(1, me);
    if (n.Row() && n.ColInt(0) >= FRIEND_REQUESTS_MOST)
      return FriendResult::TooMany;
  }
  Stmt add(s_stats.db, "INSERT OR REPLACE INTO friend_request(src, dst, at, declined) VALUES (?, ?, ?, 0)");
  add.Text(1, me).Text(2, other).Int(3, wall).Run();
  FriendNews(me);
  FriendNews(other);
  FriendPushTo(other, FriendPushKind::Request, me, nullptr);
  return FriendResult::Done;
}

FriendResult FriendAccept(const std::string& me, const std::string& other)
{
  Stmt theirs(s_stats.db, "SELECT 1 FROM friend_request WHERE src = ? AND dst = ? AND declined = 0");
  theirs.Text(1, other).Text(2, me);
  if (!theirs.Row())
    return AreFriends(me, other) ? FriendResult::Already : FriendResult::Unknown;
  if (FriendCount(me) >= FRIENDS_MOST || FriendCount(other) >= FRIENDS_MOST)
    return FriendResult::TooMany;
  return FriendRequest(me, other);  // (theirs there: both friends)
}

FriendResult FriendInviteTo(const std::string& me, const std::string& other, const std::string& room_code,
                            const std::string& console, const std::string& game)
{
  // (A friend online that shows it, or anyone in Connected - the owner's "invitarlo a jugar o desafiarlo".)
  if (me == other)
    return FriendResult::Self;
  if (!(AreFriends(me, other) && FriendOnline(other)) && !InConnected(other))
    return FriendResult::Offline;
  // (Our room: one we are a player of.)
  const auto room = s_rooms.find(room_code);
  bool ours = false;
  if (room != s_rooms.end())
  {
    for (const Slot& s : room->second.members)
      ours = ours || (s.used && s.friend_code == me);
  }
  if (!ours)
    return FriendResult::Unknown;
  // (Ours to that friend again: the newer one; five of ours waiting at most.)
  s_invites.erase(std::remove_if(s_invites.begin(), s_invites.end(),
                                 [&](const FriendInvite& i) { return i.from == me && i.to == other; }),
                  s_invites.end());
  int mine = 0;
  for (const FriendInvite& i : s_invites)
    mine += i.from == me ? 1 : 0;
  if (mine >= 5)
    return FriendResult::TooMany;
  FriendInvite i;
  i.id = s_invite_next++;
  if (s_invite_next == 0)
    s_invite_next = 1;
  i.from = me;
  i.to = other;
  i.room = room_code;
  i.console = console;
  i.game = game;
  i.at = Now();
  s_invites.push_back(i);
  if (s_invites.size() > 4096)
    s_invites.erase(s_invites.begin());
  FriendNews(other);
  FriendPushTo(other, FriendPushKind::Invite, me, &i);
  return FriendResult::Done;
}

void OnFriendAct(Reader& r, const sockaddr_in& from, size_t size, AddressState& state)
{
  uint32_t nonce = 0;
  if (!CheckCookie(r, from, size, &nonce))
    return;
  const uint8_t* key = r.Bytes(WORLD_KEY_SIZE);
  const uint8_t action = r.U8();
  const std::string other = r.Str(PLAYER_CODE_SIZE);
  std::string room, console, game;
  uint32_t invite_id = 0;
  bool yes = false;
  if (action == static_cast<uint8_t>(FriendAction::Invite))
  {
    room = r.Str(CODE_LENGTH);
    console = Token(r.Str(MAX_CONSOLE), MAX_CONSOLE);
    game = CleanText(r.Str(MAX_TOP_TITLE), MAX_TOP_TITLE, "");
  }
  else if (action == static_cast<uint8_t>(FriendAction::InviteAnswer))
  {
    invite_id = r.U32();
    yes = r.U8() != 0;
  }
  std::string text;  // ((02.02) a message's)
  if (action == static_cast<uint8_t>(FriendAction::Message))
    text = CleanText(r.Str(MAX_FRIEND_MESSAGE), MAX_FRIEND_MESSAGE, "");
  if (!r.Ok() || !key || !state.friends.Take(Now(), 5.0, 40.0) || !FriendTables())
    return;
  const std::string me = ChatCode(key);
  FriendResult result = FriendResult::Unknown;
  const bool code_ok = IsPlayerCode(other);
  switch (static_cast<FriendAction>(action))
  {
  case FriendAction::Request:
    result = code_ok ? FriendRequest(me, other) : FriendResult::Unknown;
    break;
  case FriendAction::Accept:
    result = code_ok ? FriendAccept(me, other) : FriendResult::Unknown;
    break;
  case FriendAction::Decline:
  {
    Stmt q(s_stats.db, "UPDATE friend_request SET declined = 1, at = ? WHERE src = ? AND dst = ? AND declined = 0");
    q.Int(1, WallNow()).Text(2, other).Text(3, me).Run();
    result = sqlite3_changes(s_stats.db) > 0 ? FriendResult::Done : FriendResult::Unknown;
    FriendNews(me);
    break;
  }
  case FriendAction::Remove:
  {
    if (!AreFriends(me, other))
    {
      result = FriendResult::NotFriends;
      break;
    }
    Stmt q(s_stats.db, "DELETE FROM friend_pair WHERE (a = ? AND b = ?) OR (a = ? AND b = ?)");
    q.Text(1, me).Text(2, other).Text(3, other).Text(4, me).Run();
    FriendNews(me);
    FriendNews(other);
    FriendPushTo(other, FriendPushKind::Removed, me, nullptr);
    result = FriendResult::Done;
    break;
  }
  case FriendAction::Cancel:
  {
    Stmt q(s_stats.db, "DELETE FROM friend_request WHERE src = ? AND dst = ? AND declined = 0");
    q.Text(1, me).Text(2, other).Run();
    result = sqlite3_changes(s_stats.db) > 0 ? FriendResult::Done : FriendResult::Unknown;
    FriendNews(me);
    FriendNews(other);
    break;
  }
  case FriendAction::Invite:
    result = code_ok ? FriendInviteTo(me, other, room, console, game) : FriendResult::Unknown;
    break;
  case FriendAction::Message:
  {
    // ((02.02, the owner: "en amigos que pueda iniciar un chat directo con él") To a friend online whose app shows
    // them, at once; kept nowhere (not even in memory). At most one a second and 20 a minute from a player.
    static std::unordered_map<std::string, std::deque<double>> sent;
    std::deque<double>& times = sent[me];
    const double t = Now();
    while (!times.empty() && t - times.front() > 60.0)
      times.pop_front();
    const auto online = s_presence.find(other);
    if (!code_ok || text.empty())
      result = FriendResult::Unknown;
    else if (!AreFriends(me, other))
      result = FriendResult::NotFriends;
    else if (times.size() >= 20 || (!times.empty() && t - times.back() < 1.0))
      result = FriendResult::TooMany;
    else if (online == s_presence.end() || t - online->second.at > FRIEND_ONLINE_SECONDS ||
             !(online->second.flags & FRIEND_TAKES_MESSAGES))
      result = FriendResult::Offline;
    else
    {
      times.push_back(t);
      FriendPushTo(other, FriendPushKind::Message, me, nullptr, false, text);
      result = FriendResult::Done;
    }
    if (sent.size() > 20000)
      sent.clear();
    break;
  }
  case FriendAction::InviteAnswer:
  {
    const auto it = std::find_if(s_invites.begin(), s_invites.end(),
                                 [&](const FriendInvite& i) { return i.id == invite_id && i.to == me; });
    if (it == s_invites.end() || Now() - it->at > FRIEND_INVITE_SECONDS)
    {
      result = FriendResult::Unknown;
      break;
    }
    const std::string inviter = it->from;
    s_invites.erase(it);
    FriendNews(me);
    FriendPushTo(inviter, FriendPushKind::Answered, me, nullptr, yes);
    result = FriendResult::Done;
    break;
  }
  default:
    return;
  }
  if (s_verbose)
    std::printf("friends: %s: action %u about %s: %u\n", me.c_str(), action, other.c_str(),
                static_cast<unsigned>(result));
  uint8_t buf[64];
  Writer w(buf, sizeof(buf));
  w.Header(Type::FriendActAnswer);
  w.U32(nonce);
  w.U8(action);
  w.U8(static_cast<uint8_t>(result));
  w.Str(other, PLAYER_CODE_SIZE);
  if (w.Ok())
    Send(from, buf, w.Size());
}
