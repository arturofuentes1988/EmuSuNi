// EmuSuNi - online play's main server: nicknames kept for their players. GPL-2.0-or-later (see LICENSE).
// Included by emusuni-netd.cpp after its statistics (s_stats, the Stmt helpers, WallNow).
//
// ((02.15, Gabriel via the owner: «¿Visto lo de poder cambiar el nombre y usar el mismo que otro usuario?») A nickname
// is the first player code's that uses it (NetProto::NickKey: its case, accents, spaces and signs left aside) until
// NICK_KEEP_DAYS after that code last used it; each code keeps one - a new one lets the one before go -, and "Player"
// (no name chosen) is everyone's. ShownNick: what the others see - its own for its code, another code's with a mark
// (NickMarked: three letters of its own code), an app without a code (before 01.92) marked "2" when it is kept. Every
// place a nickname comes in goes through it (Create, Join, WorldSay, FriendPing), so the rooms, the chats, Connected and
// the rankings show the same; FriendPong tells an app of 02.15 on that its name is another's (its tail). Kept in
// stats.db (nick_owner), read once into memory; without the statistics' store nothing is kept and nothing marked.

struct NickOwner
{
  std::string code, nick;
  int64_t used = 0;  // (when its code last used it: wall seconds)
  int64_t saved = 0;
};
std::unordered_map<std::string, NickOwner> s_nick_owner;   // by NickKey
std::unordered_map<std::string, std::string> s_nick_of;    // a code's kept name's key

bool NickTables()
{
  static bool made = false, failed = false;
  if (!s_stats.on || !s_stats.db || failed)
    return false;
  if (!made)
  {
    StoreExec(s_stats.db,
              "CREATE TABLE IF NOT EXISTS nick_owner(key TEXT PRIMARY KEY, code TEXT, nick TEXT, used INT) WITHOUT ROWID;"
              "CREATE INDEX IF NOT EXISTS nick_owner_code ON nick_owner(code);");
    Stmt q(s_stats.db, "SELECT key, code, nick, used FROM nick_owner");
    size_t read = 0;
    while (q.Row())
    {
      NickOwner o;
      o.code = q.ColText(1);
      o.nick = q.ColText(2);
      o.used = o.saved = q.ColInt(3);
      const std::string key = q.ColText(0);
      s_nick_of[o.code] = key;
      s_nick_owner[key] = std::move(o);
      read++;
    }
    std::printf("nicks: %zu kept nickname(s)\n", read);
    made = true;
  }
  return true;
}

void NickForget(const std::string& key)
{
  const auto it = s_nick_owner.find(key);
  if (it == s_nick_owner.end())
    return;
  if (const auto of = s_nick_of.find(it->second.code); of != s_nick_of.end() && of->second == key)
    s_nick_of.erase(of);
  s_nick_owner.erase(it);
  Stmt d(s_stats.db, "DELETE FROM nick_owner WHERE key = ?");
  d.Text(1, key).Run();
}

void NickSave(const std::string& key, NickOwner& o)
{
  o.saved = o.used;
  Stmt s(s_stats.db, "INSERT OR REPLACE INTO nick_owner(key, code, nick, used) VALUES (?, ?, ?, ?)");
  s.Text(1, key).Text(2, o.code).Text(3, o.nick).Int(4, o.used).Run();
}

// What the others see of `nick` from `code` ("" an app without a code); *taken: another code keeps it.
std::string ShownNick(const std::string& code, const std::string& nick, bool* taken = nullptr)
{
  if (taken)
    *taken = false;
  if (nick.empty() || nick == "Player" || !NickTables())
    return nick;
  const std::string key = NickKey(nick);
  if (key.empty() || key == "player")
    return nick;
  const int64_t now = WallNow();
  auto it = s_nick_owner.find(key);
  if (it != s_nick_owner.end() && it->second.code != code && now - it->second.used > int64_t{NICK_KEEP_DAYS} * 86400)
  {
    std::printf("nicks: \"%s\" let go (%s didn't use it in %d days)\n", it->second.nick.c_str(),
                it->second.code.c_str(), NICK_KEEP_DAYS);
    NickForget(key);
    it = s_nick_owner.end();
  }
  if (code.empty())
    return it != s_nick_owner.end() ? NickMarked(nick, "2") : nick;
  if (it == s_nick_owner.end())
  {
    // Its now - the one it kept before let go.
    if (const auto before = s_nick_of.find(code); before != s_nick_of.end())
      NickForget(before->second);
    NickOwner& o = s_nick_owner[key];
    o.code = code;
    o.nick = nick;
    o.used = now;
    s_nick_of[code] = key;
    NickSave(key, o);
    return nick;
  }
  NickOwner& o = it->second;
  if (o.code == code)
  {
    o.used = now;
    if (o.nick != nick || now - o.saved > 86400)  // (its use written once a day at most)
    {
      o.nick = nick;
      NickSave(key, o);
    }
    return nick;
  }
  if (taken)
    *taken = true;
  return NickMarked(nick, code.substr(0, 3));
}
