# Testing

Status per master `531c917` (574 native / 83 forward). Ada dua lapis
bukti: test otomatis host (helper header-only + self-test mock
gateway, di bawah) dan **QA live 22 Desember 2026** dengan bot
testing sungguhan di guild testing — run final **549 PASS / 0 FAIL /
128 SKIP**, matriks per item ledger **229 LULUS / 0 GAGAL / 120
TIDAK-BISA-DIUJI** dari 349 item target (bukti:
[QA-RESULTS.md](QA-RESULTS.md); lanjutan 120 item yang belum teruji:
[FUTURE-QA.md](FUTURE-QA.md)). Yang masih belum teruji runtime
adalah skenario gateway paksa (zombie, op 9, close code tertentu)
karena plugin belum bisa diarahkan ke mock (lihat
[Keterbatasan](#keterbatasan-plugin-belum-bisa-ke-mock)); perilaku
gateway dasar (identify, heartbeat, dispatch, resume jalur normal)
terverifikasi lewat QA live.

## Test otomatis yang ada

```sh
tests/run-tests.sh
```

Script ini, dari direktori kerja mana pun:

1. Mengompilasi `tests/test_utils.cpp` sebagai binary host 64-bit
   (`g++ -std=c++14`, override lewat `CXX=...`) dan menjalankannya.
   Exit nonzero bila ada check gagal.
2. Menjalankan self-test mock gateway
   (`python3 tests/mock_gateway.py --self-test`, override lewat
   `PYTHON=...`, lewati dengan `SKIP_MOCK_SELF_TEST=1`).

Kenapa host 64-bit: plugin adalah `.so` 32-bit dan tidak bisa
dieksekusi di VM pengembangan 64-bit. Yang diuji adalah header yang
memang bebas dependensi plugin/jaringan:

| Header | Dependensi | Yang dicakup |
|---|---|---|
| `src/utils.hpp` | `<json.hpp>` (`libs/json`, nlohmann 3.5.0) + stdlib | `ParseSnowflake` valid/invalid/overflow (termasuk `uint64` max dan +1), `TryGetJson*` tipe salah (angka bukan string, `1` bukan bool, `1.5` bukan int, `uint64` > `INT64_MAX` tidak wrap), `ParseJsonSafe` malformed, `UrlEncode*` (spasi `%20`, `/ ? # & = + %`, CRLF, UTF-8 per byte), `ComputeBackoffMs`/`FullJitterBackoffMs` bounds, `RetryAfterSecondsToMs(0.5) == 500` + cap/NaN/inf, `RedactSecrets` (`Bot`/`Bearer`/`Authorization:`/`"token":`/`token=`), `DumpJsonForLog`/`TruncateForLog` potong + redaksi |
| `src/misc.hpp` | stdlib | `ConvertStrToData` string utuh harus terkonsumsi (`"12x"`, `"1.5"` untuk int, hex float, inf/nan ditolak; dest tidak disentuh saat gagal), `ConvertDataToStr` append/`INT64_MIN`/basis 16/bool |
| `src/types.hpp` | `src/sdk.hpp` → `libs/sdk/amx` (perlu `-DLINUX`, sama seperti build plugin; `cell` tetap 32-bit dan itu diasertakan) | Nilai `DiscordChannelType`/`DiscordCommandOptionType`, `IsThreadChannelType`, `IsKnown*` (7/8/9 tidak dikenal), konstanta `INVALID_*` |

Catatan temuan saat menulis test: nlohmann mem-parse integer
non-negatif sebagai `number_unsigned`, jadi validasi `IsValidJson(...,
number_integer)` akan menolak field integer positif Discord. Pakai
`TryGetJsonInt` (sudah menerima keduanya) atau cek kedua tipe.

Yang **tidak** dicakup test otomatis host: `Logger` (butuh fmt),
semua `.cpp` (Bot/Http/WebSocket/natives), threading/dispatcher,
REST, dan perilaku gateway. Hijau di sini saja bukan bukti plugin
jalan — bukti runtime-nya adalah QA live di bawah: gamemode uji
Pawn ter-compile dengan `pawncc` terhadap
`discord-connector.inc` hasil build, plugin dimuat open.mp, dan
native/forward gelombang A–D dijalankan terhadap bot Discord
sungguhan (549 PASS / 0 FAIL / 128 SKIP; 44/83 forward terbukti
fire dengan handler). Yang tetap belum teruji adalah 120 item
TIDAK-BISA-DIUJI di matriks QA (OAuth2 user, interaksi manusia,
member kedua, owner-only/destruktif, entitlement produksi, fitur
guild nonaktif, endpoint dinonaktifkan Discord — alasan per item di
[QA-RESULTS.md](QA-RESULTS.md), rencana lanjutannya di
[FUTURE-QA.md](FUTURE-QA.md)), skenario gateway paksa lewat mock
(plugin belum bisa diarahkan ke mock; usulan `discord_gateway_url`
di bawah masih berlaku, belum diimplementasikan), voice transport
audio (di luar ledger), dan build Windows. Angka cakupan API ada di
[API-COVERAGE.md](API-COVERAGE.md) (ledger 349/349) dan tidak
diubah oleh dokumen ini.

## QA live (22 Desember 2026)

Cara uji live yang terbukti jalan, ringkasnya:

1. Build plugin + `.inc` dengan resep [BUILDING.md](BUILDING.md)
   (`./setup-build.sh --build --force-conan-openssl`, Conan di venv).
2. Compile gamemode uji Pawn dengan `pawncc` terhadap
   `discord-connector.inc` hasil build. Gamemode QA memanggil
   native per domain dan memasang handler pencatat forward;
   hasil tiap cek dicatat sebagai PASS/FAIL/SKIP per domain
   (message, channel, guild, emoji, interaction, automod, user,
   error, extra).
3. Jalankan server open.mp 1.6.7 (Linux x86) dengan plugin
   `discord-connector.so` dan gamemode uji itu. Di VM pengembangan
   yang memblokir eksekusi biner 32-bit secara native, server
   dijalankan di bawah `qemu-i386`; di host x86 biasa langkah ini
   tidak perlu.
4. Arahkan bot ke bot testing di guild testing khusus (token lewat
   config server, tidak dicatat di dokumen/log yang dibagikan).
   Objek uji berprefix `dcc-qa-` dan dibersihkan modul
   masing-masing sesudah run.

Hasil run final 22 Desember 2026: **549 PASS / 0 FAIL / 128 SKIP**
di 9 domain, 44/83 forward terbukti fire dengan handler menerima
argumen. Matriks per item ledger (349 target): **229 LULUS / 0
GAGAL / 120 TIDAK-BISA-DIUJI** (+16 N/A di luar target), setiap
TIDAK-BISA-DIUJI beralasan spesifik — bukti dan alasannya di
[QA-RESULTS.md](QA-RESULTS.md), dan 120 item itu adalah daftar
kerja [FUTURE-QA.md](FUTURE-QA.md). SKIP di run dan
TIDAK-BISA-DIUJI di matriks bukan kegagalan tersembunyi: keduanya
berarti jalur itu tidak bisa dipaksa di lingkungan QA ini (mis.
butuh klik manusia, OAuth2 user, atau entitlement produksi),
bukan bahwa jalurnya terbukti benar.

## Mock gateway

`tests/mock_gateway.py` — server WebSocket RFC 6455 murni stdlib
Python 3 (library `websockets` tidak ada di VM dev; framing ditulis
manual: handshake, frame termasking dari klien, fragmentasi,
ping/pong, close). Token di payload Identify/Resume tidak pernah
di-log, hanya keberadaan/panjangnya.

```sh
python3 tests/mock_gateway.py --scenario normal
python3 tests/mock_gateway.py --scenario zombie --heartbeat-interval-ms 2000
python3 tests/mock_gateway.py --scenario close --close-code 4004
python3 tests/mock_gateway.py --help
```

Alur dasar per koneksi: kirim Hello (op 10, `heartbeat_interval`
dapat diatur; plugin meng-clamp 1000..120000 ms, Discord asli
~41250) → terima Identify (op 2) atau Resume (op 6) → kirim READY
(berisi `session_id` + `resume_gateway_url`) atau RESUMED → jawab
heartbeat (op 1) dengan ACK (op 11). Server menerima koneksi
berurutan tanpa batas (untuk skenario reconnect/resume), kecuali
`--once`. `--tls-cert/--tls-key` menyalakan `wss://`.

### Skenario (dari daftar uji audit-network)

Aksi skenario dijalankan `--action-delay` detik sesudah READY
(default 2). Kolom "diharapkan" adalah perilaku yang dijanjikan kode
`src/WebSocket.cpp` saat ini — skenario paksa ini **belum dijalankan
ke plugin** (plugin belum bisa diarahkan ke mock, lihat
keterbatasan di bawah); yang terverifikasi runtime adalah jalur
gateway normal lewat QA live di atas.

| Skenario | Mock melakukan | Diharapkan dari plugin |
|---|---|---|
| `normal` | Hello/READY, ACK semua heartbeat | Identify sesudah Hello (bukan sebelumnya), heartbeat pertama sesudah `interval * jitter`, tetap Ready |
| `zombie` | READY, lalu ACK ditahan selamanya | Heartbeat berikutnya jatuh tempo tanpa ACK → tutup 4000, reconnect, Resume (op 6) ke `resume_gateway_url`, terima RESUMED |
| `op1` | Kirim op 1 sesudah READY | Heartbeat segera dikirim, rantai timer tidak bergeser |
| `op7` | Kirim op 7 Reconnect | Tutup 4000, reconnect, Resume |
| `op9-resumable` | Kirim op 9 `d=true` | Reconnect + Resume |
| `op9-fresh` | Kirim op 9 `d=false` | Tunggu acak 1–5 dtk, session/seq dibersihkan, Identify segar (bukan Resume) |
| `close --close-code 4000` (juga 4001/4002/4003/4005/4008/1000/1001) | Close frame berkode | Reconnect + Resume bila session ada |
| `close --close-code 4007` / `4009` | Close frame berkode | Session dibersihkan, reconnect + Identify segar |
| `close --close-code 4004` (juga 4010–4014) | Close frame berkode | **Berhenti permanen**, log error keras, tanpa reconnect |
| `malformed` | Kirim teks non-JSON, array, `op` string, dispatch `t` bukan string, opcode 99 | Payload diabaikan + log warning, koneksi dan heartbeat tetap jalan, tidak crash |
| `message` | Dispatch `MESSAGE_CREATE` contoh | Event diteruskan ke handler/cache seperti biasa |
| `hello-delay` | Hello ditunda `--action-delay` detik | Deadline Hello (30 dtk) memicu reconnect 4000 bila delay melewatinya |

Belum ada skenario mock untuk: payload raksasa (>16 MB
`read_message_max`), presence+heartbeat bersamaan (write konkuren),
reconnect saat write tertunda, dan REST 429/`retry_after` (itu jalur
HTTP, bukan gateway). Itu sisa daftar audit yang belum ter-cover alat.

## Keterbatasan: plugin belum bisa ke mock

Mock di atas **belum bisa dipakai menguji plugin sungguhan**, karena:

1. URL gateway di-hardcode: `src/Network.cpp` memanggil
   `m_WebSocket->Initialize(token, "gateway.discord.gg", intents)`.
   Tidak ada kunci config/env untuk menggantinya. (`resume_gateway_url`
   dari READY sudah dihormati untuk resume, tapi READY pertama tetap
   harus datang dari gateway asli.)
2. Koneksi selalu TLS dengan verifikasi peer + hostname
   (`src/WebSocket.cpp`). Mock `ws://127.0.0.1` polos akan ditolak di
   handshake TLS; mock `wss://` butuh sertifikat yang dipercaya store
   sistem dan SAN yang cocok dengan host yang di-dial.
3. REST tetap ke `discord.com`, jadi native yang memanggil REST akan
   gagal dengan token palsu — uji mock hanya bermakna untuk jalur
   gateway.

### Usulan: config `discord_gateway_url`

Tambahan kecil yang membuka semua skenario di atas (belum
diimplementasikan; di luar slice test ini):

- Kunci config `discord_gateway_url` di `server.cfg`/`config.json`
  (sejajar `discord_bot_token`/`discord_bot_intents`) dan/atau env
  `DCC_GATEWAY_URL`, diteruskan `main.cpp` → `Network::Initialize` →
  `WebSocket::Initialize` menggantikan string hardcode.
- Nilai berupa URL penuh, mis. `ws://127.0.0.1:8765/?encoding=json&v=10`
  atau `wss://gateway.discord.gg/?encoding=json&v=10` (default bila
  kosong). Parser `ParseGatewayUrl` yang sudah ada tinggal dipakai
  untuk jalur awal juga, bukan hanya resume.
- Skema `ws://` (tanpa TLS) hanya diterima untuk host loopback
  (`127.0.0.1`/`localhost`/`::1`) dan di-log sebagai mode test,
  supaya token bot asli tidak pernah terkirim plaintext ke jaringan.
  `wss://` tetap verifikasi penuh seperti sekarang.
- Dengan itu, uji manualnya: jalankan mock, set
  `discord_gateway_url ws://127.0.0.1:8765` + token palsu apa pun,
  start server SA-MP/open.mp, dan cocokkan log mock + log plugin
  dengan kolom "diharapkan" di tabel skenario.

Sampai usulan itu masuk, bukti runtime mock adalah self-test-nya
sendiri (klien raw-socket: handshake, Hello, Identify→READY,
heartbeat→ACK, close 4004, ACK zombie ditahan) yang ikut jalan di
`tests/run-tests.sh` — bukti perilaku plugin terhadap gateway
sungguhan datang dari QA live, bukan dari mock.

## Status jujur

- **Terbukti otomatis (host):** helper
  `utils.hpp`/`misc.hpp`/`types.hpp` sesuai tabel di atas; mock
  gateway benar secara protokol untuk alur dasar + close + zombie
  di sisi server.
- **Terbukti live (22 Desember 2026):** plugin + gamemode uji
  ter-compile `pawncc` jalan di open.mp 1.6.7 (qemu-i386) melawan
  bot Discord sungguhan — run final 549 PASS / 0 FAIL / 128 SKIP,
  matriks 229 LULUS / 0 GAGAL / 120 TIDAK-BISA-DIUJI dari 349 item
  target, 44/83 forward terbukti fire. Bukti:
  [QA-RESULTS.md](QA-RESULTS.md).
- **Belum terbukti:** 120 item TIDAK-BISA-DIUJI itu (lanjutan:
  [FUTURE-QA.md](FUTURE-QA.md)), skenario gateway paksa di tabel
  mock (zombie/op 9/close code — butuh usulan `discord_gateway_url`
  di atas), voice transport audio (di luar ledger), dan build
  Windows. Publish/release belum dilakukan. Klaim ledger di
  [API-COVERAGE.md](API-COVERAGE.md) tidak berubah oleh test ini;
  QA memverifikasi pemetaannya, bukan mengubah status item.
