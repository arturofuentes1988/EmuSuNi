// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).

#include "MegaCrypto.h"

#include <cstring>

#include <mbedtls/aes.h>

#include "Json.h"

namespace jsp
{

namespace Mega
{
namespace
{
int B64Value(char c)
{
  if (c >= 'A' && c <= 'Z')
    return c - 'A';
  if (c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if (c >= '0' && c <= '9')
    return c - '0' + 52;
  if (c == '-' || c == '+')
    return 62;
  if (c == '_' || c == '/')
    return 63;
  return -1;
}

void Encrypt(mbedtls_aes_context* aes, const uint8_t in[16], uint8_t out[16])
{
  mbedtls_aes_crypt_ecb(aes, MBEDTLS_AES_ENCRYPT, in, out);
}

void Increment(uint8_t ctr[16])
{
  for (int k = 15; k >= 0; k--)
    if (++ctr[k] != 0)
      break;
}

void SetCounter(const FileKey& key, int64_t offset, uint8_t ctr[16])
{
  memcpy(ctr, key.nonce, 8);
  uint64_t block = static_cast<uint64_t>(offset) / 16;
  for (int k = 15; k >= 8; k--)
  {
    ctr[k] = static_cast<uint8_t>(block & 0xFF);
    block >>= 8;
  }
}

constexpr int64_t SMALL_CHUNKS_END = 0x480000;  // 128 KB * (1 + 2 + ... + 8)
constexpr int64_t MB = 0x100000;
}  // namespace

bool Base64UrlDecode(const std::string& text, std::string* out)
{
  out->clear();
  uint32_t bits = 0;
  int count = 0;
  for (const char c : text)
  {
    if (c == '=' || c == ' ' || c == '\n' || c == '\r')
      continue;
    const int v = B64Value(c);
    if (v < 0)
      return false;
    bits = (bits << 6) | static_cast<uint32_t>(v);
    count += 6;
    if (count >= 8)
    {
      count -= 8;
      out->push_back(static_cast<char>((bits >> count) & 0xFF));
    }
  }
  return true;
}

std::string Base64UrlEncode(const std::string& raw)
{
  static const char* ABC = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string out;
  uint32_t bits = 0;
  int count = 0;
  for (const char ch : raw)
  {
    bits = (bits << 8) | static_cast<unsigned char>(ch);
    count += 8;
    while (count >= 6)
    {
      count -= 6;
      out.push_back(ABC[(bits >> count) & 63]);
    }
  }
  if (count > 0)
    out.push_back(ABC[(bits << (6 - count)) & 63]);
  return out;
}

bool MakeFileKey(const std::string& raw, FileKey* out)
{
  if (raw.size() != 32)
    return false;
  const auto* k = reinterpret_cast<const uint8_t*>(raw.data());
  for (int i = 0; i < 16; i++)
    out->aes[i] = k[i] ^ k[16 + i];
  memcpy(out->nonce, k + 16, 8);
  memcpy(out->mac, k + 24, 8);
  return true;
}

std::string NodeAesKey(const std::string& raw)
{
  if (raw.size() == 32)
  {
    std::string key(16, '\0');
    for (int i = 0; i < 16; i++)
      key[i] = static_cast<char>(raw[i] ^ raw[16 + i]);
    return key;
  }
  return raw.size() >= 16 ? raw.substr(0, 16) : std::string();
}

bool DecryptName(const std::string& at_b64, const std::string& aes16, std::string* name)
{
  std::string data;
  if (aes16.size() != 16 || !Base64UrlDecode(at_b64, &data) || data.empty() || data.size() % 16 != 0)
    return false;
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_dec(&aes, reinterpret_cast<const unsigned char*>(aes16.data()), 128);
  unsigned char iv[16] = {0};
  std::string plain(data.size(), '\0');
  mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, data.size(), iv, reinterpret_cast<const unsigned char*>(data.data()),
                        reinterpret_cast<unsigned char*>(&plain[0]));
  mbedtls_aes_free(&aes);
  if (plain.compare(0, 5, "MEGA{") != 0)
    return false;
  const size_t end = plain.rfind('}');
  if (end == std::string::npos)
    return false;
  Json attrs;
  if (!Json::Parse(plain.substr(4, end - 3), &attrs))
    return false;
  *name = attrs.GetStr("n");
  return !name->empty();
}

bool DecryptNodeKey(const std::string& enc_b64, const std::string& folder_key16, std::string* raw)
{
  std::string data;
  if (folder_key16.size() != 16 || !Base64UrlDecode(enc_b64, &data) || (data.size() != 16 && data.size() != 32))
    return false;
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_dec(&aes, reinterpret_cast<const unsigned char*>(folder_key16.data()), 128);
  raw->assign(data.size(), '\0');
  for (size_t k = 0; k < data.size(); k += 16)
    mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, reinterpret_cast<const unsigned char*>(data.data() + k),
                          reinterpret_cast<unsigned char*>(&(*raw)[k]));
  mbedtls_aes_free(&aes);
  return true;
}

int64_t NextChunk(int64_t start)
{
  if (start >= SMALL_CHUNKS_END)
    return start + MB;
  int64_t at = 0;
  for (int64_t size = 0x20000;; size += 0x20000)
  {
    if (at > start)
      return at;
    at += size;
    if (at > start)
      return at;
  }
}

int64_t ChunkFloor(int64_t offset)
{
  if (offset <= 0)
    return 0;
  if (offset >= SMALL_CHUNKS_END)
    return SMALL_CHUNKS_END + (offset - SMALL_CHUNKS_END) / MB * MB;
  int64_t at = 0;
  for (int64_t size = 0x20000; at + size <= offset; size += 0x20000)
    at += size;
  return at;
}

Decryptor::Decryptor(const FileKey& key, int64_t offset, const uint8_t acc[16]) : m_key(key)
{
  auto* aes = new mbedtls_aes_context;
  mbedtls_aes_init(aes);
  mbedtls_aes_setkey_enc(aes, key.aes, 128);
  m_aes = aes;
  m_pos = offset;
  m_chunk_start = offset;
  m_chunk_end = NextChunk(offset);
  SetCounter(key, offset, m_ctr);
  memcpy(m_chunk_mac, key.nonce, 8);
  memcpy(m_chunk_mac + 8, key.nonce, 8);
  memcpy(m_acc, acc, 16);
  m_cp_offset = offset;
  memcpy(m_cp_acc, acc, 16);
}

Decryptor::~Decryptor()
{
  auto* aes = static_cast<mbedtls_aes_context*>(m_aes);
  mbedtls_aes_free(aes);
  delete aes;
}

void Decryptor::Process(uint8_t* data, size_t size)
{
  auto* aes = static_cast<mbedtls_aes_context*>(m_aes);
  while (size > 0)
  {
    const int64_t left = m_chunk_end - m_pos;
    const size_t room = static_cast<size_t>(left < static_cast<int64_t>(size) ? left : static_cast<int64_t>(size));
    for (size_t i = 0; i < room; i++)
    {
      if (m_stream_off == 0)
      {
        Encrypt(aes, m_ctr, m_stream);
        Increment(m_ctr);
      }
      data[i] ^= m_stream[m_stream_off];
      m_stream_off = (m_stream_off + 1) & 15;
      m_block[m_block_len++] = data[i];
      if (m_block_len == 16)
      {
        for (int k = 0; k < 16; k++)
          m_chunk_mac[k] ^= m_block[k];
        Encrypt(aes, m_chunk_mac, m_chunk_mac);
        m_block_len = 0;
      }
    }
    if (room > 0)
      m_chunk_has_data = true;
    m_pos += static_cast<int64_t>(room);
    data += room;
    size -= room;
    if (m_pos == m_chunk_end)
      EndChunk();
  }
}

void Decryptor::EndChunk()
{
  auto* aes = static_cast<mbedtls_aes_context*>(m_aes);
  if (m_block_len > 0)
  {
    memset(m_block + m_block_len, 0, 16 - m_block_len);
    for (int k = 0; k < 16; k++)
      m_chunk_mac[k] ^= m_block[k];
    Encrypt(aes, m_chunk_mac, m_chunk_mac);
    m_block_len = 0;
  }
  for (int k = 0; k < 16; k++)
    m_acc[k] ^= m_chunk_mac[k];
  Encrypt(aes, m_acc, m_acc);
  memcpy(m_chunk_mac, m_key.nonce, 8);
  memcpy(m_chunk_mac + 8, m_key.nonce, 8);
  m_chunk_has_data = false;
  m_chunk_start = m_chunk_end;
  m_chunk_end = NextChunk(m_chunk_start);
  // (Solo en un borde de verdad: la MAC acumulada vale para reanudar desde ahí.)
  if (m_pos == m_chunk_start)
  {
    m_cp_offset = m_pos;
    memcpy(m_cp_acc, m_acc, 16);
    m_cp_new = true;
  }
}

bool Decryptor::TakeCheckpoint()
{
  const bool was = m_cp_new;
  m_cp_new = false;
  return was;
}

bool Decryptor::Finish()
{
  auto* aes = static_cast<mbedtls_aes_context*>(m_aes);
  if (m_chunk_has_data)
    EndChunk();
  else if (m_pos == 0)
  {
    // Un archivo vacío: un trozo de un bloque de ceros (así lo calcula MEGA).
    uint8_t zero[16] = {0};
    for (int k = 0; k < 16; k++)
      m_chunk_mac[k] ^= zero[k];
    Encrypt(aes, m_chunk_mac, m_chunk_mac);
    for (int k = 0; k < 16; k++)
      m_acc[k] ^= m_chunk_mac[k];
    Encrypt(aes, m_acc, m_acc);
  }
  uint8_t mac[8];
  for (int k = 0; k < 4; k++)
  {
    mac[k] = m_acc[k] ^ m_acc[4 + k];
    mac[4 + k] = m_acc[8 + k] ^ m_acc[12 + k];
  }
  return memcmp(mac, m_key.mac, 8) == 0;
}

void CtrXor(const FileKey& key, int64_t offset, uint8_t* data, size_t size)
{
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  mbedtls_aes_setkey_enc(&aes, key.aes, 128);
  uint8_t ctr[16], stream[16];
  SetCounter(key, offset, ctr);
  for (size_t i = 0; i < size; i++)
  {
    if (i % 16 == 0)
    {
      Encrypt(&aes, ctr, stream);
      Increment(ctr);
    }
    data[i] ^= stream[i % 16];
  }
  mbedtls_aes_free(&aes);
}
}  // namespace Mega
}  // namespace jsp
