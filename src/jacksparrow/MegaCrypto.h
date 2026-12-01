// EmuSuNi - JackSparrow (the download manager) inside EmuSuNi, namespace jsp. GPL-2.0-or-later (see LICENSE).
// Ported from JackSparrow (GestorDescargasPS4/src, same author): its texts' keys in English (PS4Lang::T).
//
// El cifrado de MEGA, con código propio sobre el AES de Mbed TLS (sin el SDK de MEGA):
// - el enlace trae la clave del archivo (32 bytes) o de la carpeta (16 bytes) en base64 "url";
// - la clave AES del archivo es k[0..15] XOR k[16..31]; el contador de AES-128-CTR empieza en k[16..23] y la MAC
//   esperada es k[24..31];
// - la MAC: el archivo en trozos (128 KB, 256 KB... hasta 1 MB, luego 1 MB cada uno), la CBC-MAC de cada trozo con
//   el vector k[16..23] dos veces, y la CBC-MAC de las MAC de los trozos; sus palabras 0^1 y 2^3 son la MAC esperada;
// - los nombres (atributos "at") van en AES-CBC con vector cero: "MEGA{"n":"nombre"}";
// - las claves de los archivos de una carpeta van cifradas con la clave de la carpeta (AES-ECB).

#pragma once

#include <cstdint>
#include <string>

namespace jsp
{

namespace Mega
{
bool Base64UrlDecode(const std::string& text, std::string* out);
std::string Base64UrlEncode(const std::string& raw);

struct FileKey
{
  uint8_t aes[16];
  uint8_t nonce[8];
  uint8_t mac[8];
};
// 32 bytes de clave de archivo -> lo que se usa.
bool MakeFileKey(const std::string& raw32, FileKey* out);
// La clave AES de un nodo (16 bytes: de una carpeta tal cual; de un archivo, ya hecho el XOR).
std::string NodeAesKey(const std::string& raw);

// Descifra el "at" de un nodo con su clave AES (16 bytes) y saca el nombre. false si no es "MEGA{...}".
bool DecryptName(const std::string& at_b64, const std::string& aes16, std::string* name);
// Descifra una clave de nodo (16 o 32 bytes, base64) con la clave de la carpeta (AES-ECB).
bool DecryptNodeKey(const std::string& enc_b64, const std::string& folder_key16, std::string* raw);

// Dónde empieza el trozo que sigue al que empieza en `start` (128 KB, 256 KB... 1 MB, 1 MB...).
int64_t NextChunk(int64_t start);
// El mayor comienzo de trozo que no pasa de `offset` (para reanudar en un borde).
int64_t ChunkFloor(int64_t offset);

// Descifra el archivo a medida que llega y lleva su MAC. Se puede guardar y retomar en un borde de trozo.
class Decryptor
{
public:
  // `offset`: dónde empieza (un borde de trozo: 0 o lo que dijo Checkpoint); `acc`: la MAC acumulada hasta ahí
  // (16 bytes, ceros al principio).
  Decryptor(const FileKey& key, int64_t offset, const uint8_t acc[16]);
  ~Decryptor();
  Decryptor(const Decryptor&) = delete;
  Decryptor& operator=(const Decryptor&) = delete;

  // Descifra `size` bytes en su lugar y los cuenta para la MAC.
  void Process(uint8_t* data, size_t size);
  // El último borde de trozo pasado y la MAC acumulada hasta él (lo que se guarda para reanudar).
  int64_t CheckpointOffset() const { return m_cp_offset; }
  const uint8_t* CheckpointAcc() const { return m_cp_acc; }
  // ¿Se pasó un borde desde la última vez que se preguntó?
  bool TakeCheckpoint();
  int64_t Offset() const { return m_pos; }
  // Al final: true si la MAC del archivo es la del enlace.
  bool Finish();

private:
  void EndChunk();
  void* m_aes;  // mbedtls_aes_context
  FileKey m_key;
  int64_t m_pos;            // bytes procesados desde el inicio del archivo
  int64_t m_chunk_start;    // el trozo en curso
  int64_t m_chunk_end;
  uint8_t m_ctr[16];        // contador AES-CTR
  uint8_t m_stream[16];     // bloque de flujo en uso
  size_t m_stream_off = 0;  // bytes usados de m_stream
  uint8_t m_chunk_mac[16];
  uint8_t m_block[16];      // bloque de texto claro a medio juntar
  size_t m_block_len = 0;
  bool m_chunk_has_data = false;
  uint8_t m_acc[16];
  int64_t m_cp_offset;
  uint8_t m_cp_acc[16];
  bool m_cp_new = false;
};

// Para la prueba del PC: cifra en el lugar (CTR es su propio inverso) sin tocar la MAC.
void CtrXor(const FileKey& key, int64_t offset, uint8_t* data, size_t size);
}  // namespace Mega
}  // namespace jsp
