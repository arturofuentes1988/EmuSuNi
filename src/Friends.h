// EmuSuNi - Super Nintendo for PS4. GPL-2.0-or-later (see LICENSE).
#pragma once

// (01.92, the owner: "crear un sistema de amigos, enviar solicitudes de amistad a los que voy jugando en línea y poder
// desafiarlos o invitarlos a jugar, que diga si está online o no") The friends: a thread of its own, on a socket of its
// own, tells the main server we are on (NetProto's FriendPing: every NetProto::FRIEND_PING_EVERY seconds while we have
// friends, a request or an invitation, or the Online tab's Friends page shows; every FRIEND_PING_IDLE else), asks for
// the lists while the page shows, does what the menu asks (a request, an answer, an invitation to our room) and keeps
// the server's news (a request for us, ours accepted, an invitation...) for the menu to show. We are our code - the
// server's HMAC of netplay.ini's chat key, the world chat's -, never an address; "Show My Status to My Friends: No"
// (friends.ini) and our friends see us offline; "Appear in Connected: No" and we aren't on the Online tab's Connected
// page (every player online now: nickname and what it plays) - with it, our presence goes every
// NetProto::FRIEND_PING_EVERY seconds even without friends.

#include <cstdint>
#include <string>
#include <vector>

#include "NetplayProtocol.h"

namespace Friends
{
// The menu's, once (its thread): the data folder (friends.ini), then who we are (netplay.ini's chat key in hex, the
// nickname, Show My Country) - again whenever they change.
void Start(const std::string& data_dir);
void SetIdentity(const std::string& chat_key_hex, const std::string& nick, bool show_country);
// What we do (our friends see it): the menu, a room, a game alone or online - its console and title.
void SetActivity(NetProto::FriendActivity activity, const std::string& console, const std::string& game);
bool ShowStatus();
void SetShowStatus(bool on);
bool ShowConnected();
void SetShowConnected(bool on);

// What the Online tab's Friends page shows.
constexpr int KINDS = 7;  // NetProto::FriendListKind's
// ((02.02, the owner: "en amigos que pueda iniciar un chat directo con él") A message to or from a friend, kept while
// the app runs only (the server keeps none): the newest MESSAGES_KEPT.)
struct Message
{
  std::string code, nick, text;
  bool mine = false;  // ours, to that friend
  double at = 0.0;    // Seconds()
};
constexpr size_t MESSAGES_KEPT = 30;
struct View
{
  bool started = false;
  bool answered = false;    // the server answered our presence (a server before 01.92 never does)
  double asked_for = 0.0;   // seconds since we first asked without an answer (0: answered, or not asked)
  std::string code;         // ours ("" not known yet)
  // ((02.15, Gabriel via the owner) Our nickname is another player's (the server keeps names for their first player):
  // the others see us as nick_shown ("Name·QXK") - a server before it never says so.)
  bool nick_taken = false;
  std::string nick_shown;
  int friends = 0, online = 0, incoming = 0, invites = 0;
  std::vector<NetProto::FriendEntry> lists[KINDS];
  bool listed[KINDS] = {};  // that list came once
  uint32_t serial = 0;      // one more each change
  // ((01.99) Connected's: how many more players are online with versions without the friends - they never appear
  // there, but their rooms' hosts (FRIEND_RELATION_OLDER entries) -; -1 not said: a server before 01.99.)
  int older_more = -1;
  double up_for = 0.0;  // ((01.99) seconds since Start: a server that never answers said so)
  std::vector<Message> messages;  // ((02.02) the newest first)
  std::string search;             // ((02.02) what the last search looked for (lists[Search]: what it found))
};
View GetView();
// ((02.15) A player code among our friends (their list, kept: asked for whenever we have friends) - the friends' mark
// in the rooms, the chats, Connected.)
bool IsFriend(const std::string& code);
void WantLists(bool on);  // the page shows: its lists asked for (again every few seconds, and at any news)
void WantConnected(bool on);  // the Connected page shows: its list asked for (again every few seconds)

// What the menu asks (an answer comes back by TakeResults).
void Act(NetProto::FriendAction action, const std::string& code);  // Request, Accept, Decline, Remove, Cancel
void Invite(const std::string& code, const std::string& room, const std::string& console, const std::string& game);
void AnswerInvite(uint32_t id, const std::string& code, bool yes);
// ((02.02, the owner: "un buscador de usuarios para agregar a amigos") The players whose nickname has those letters
// (NetProto::FRIEND_SEARCH_MIN at least): lists[Search] once the server answers.)
void Search(const std::string& words);
// ((02.02) A message to a friend online (NetProto::MAX_FRIEND_MESSAGE letters): its answer by TakeResults.)
void SendMessage(const std::string& code, const std::string& nick, const std::string& text);
// ((02.04, the owner: «sí, guarda el chat») The chats with friends kept on this PS4 - the server keeps none -: the
// player's data folder (Portable::UserDir(): the USB drive's with portable data), chats/<friend code>.txt, a line a
// message ("<Unix seconds>\t<1 ours, 0 theirs>\t<the friend's nickname>\t<words>"), the last CHAT_KEPT with each one (cut back
// to them past CHAT_KEPT + 50); when each one was last shown, chats/read.ini ("<code>=<Unix seconds>"). Read once, at
// the first use. A conversation: its friend, its newest message, those that came since it was last shown.
constexpr size_t CHAT_KEPT = 200;
struct Chat
{
  std::string code, nick;
  std::string last;        // its newest message's words
  bool last_mine = false;  // ours
  int64_t last_time = 0;   // its newest message's (Unix seconds)
  int unread = 0;          // theirs since it was last shown
};
struct ChatLine
{
  std::string nick, text;  // (nick: the friend's, ours too - shown as "You")
  bool mine = false;
  int64_t time = 0;  // Unix seconds
};
std::vector<Chat> Chats();                                 // the newest first
std::vector<ChatLine> ChatLines(const std::string& code);  // the oldest first
int ChatsUnread();                                         // every conversation's
void ChatShown(const std::string& code);                   // shown now: its messages read
bool DeleteChat(const std::string& code);                  // its file deleted (false: it couldn't be)
struct Result
{
  NetProto::FriendAction action = NetProto::FriendAction::Request;
  NetProto::FriendResult result = NetProto::FriendResult::Unknown;
  std::string code;
  bool answered = true;  // false: no answer from the server (three tries)
};
std::vector<Result> TakeResults();

// The server's news for us (and an invitation found in the list, its news lost), each once.
struct Notice
{
  NetProto::FriendPushKind kind = NetProto::FriendPushKind::Request;
  std::string code, nick, country;
  uint32_t id = 0;                 // an invitation's
  std::string room, console, game;  // an invitation's
  double until = 0.0;              // an invitation's end (Friends' clock: Seconds())
  bool yes = false;                // an answer's
  std::string text;                // ((02.02) a message's)
};
std::vector<Notice> TakeNotices();
double Seconds();  // the clock of Notice::until
// The newest invitation (the game's own notice while one runs - TakeNotices is the menu's): its serial, one more each
// (0: none yet).
uint32_t LastInvite(Notice* out);
}  // namespace Friends
