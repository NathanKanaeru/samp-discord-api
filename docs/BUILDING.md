# Building samp-discord-api

Plugin SA-MP/open.mp 32-bit (C++), build dengan CMake + Ninja + Conan 1.x
(Boost 1.79 header-only, fmt 7.1.3, OpenSSL 3.0.13 dari Conan atau sistem).

## Linux (Debian/Ubuntu)

```bash
git clone --recursive https://github.com/NathanKanaeru/samp-discord-api
cd samp-discord-api
./setup-build.sh            # install deps + configure + build
# atau, bila deps sudah ada:
./setup-build.sh --build --force-conan-openssl
```

Artefak:

- `build/artifact/plugins/discord-connector.so` (ELF 32-bit)
- `build/artifact/pawno/include/discord-connector.inc` (574 native + 83 forward)

Catatan:

- Butuh multilib C **dan** C++ (`gcc-multilib` + `g++-multilib`); tanpa
  libstdc++ 32-bit configure gagal di uji compiler C++.
- Conan 1.x dipasang ke venv `.venv-build/` — `pip install --user` ditolak
  di Ubuntu 23.04+ (PEP 668, externally-managed Python).
- `--force-conan-openssl` memakai OpenSSL 3.0.13 x86 dari Conan; tanpa flag
  itu CMake mencari OpenSSL sistem (perlu `libssl-dev:i386`). OpenSSL sistem
  64-bit tidak bisa di-link ke plugin 32-bit.
- Di belakang proxy TLS-intercepting, Conan butuh CA proxy:
  `CONAN_CACERT_PATH=/path/ke/bundle-ca.pem` (bundle = CA sistem + CA proxy).

## Resep terverifikasi (21 Des 2026, Ubuntu 24.04 VM)

Toolchain: gcc/g++ 13.3.0 (+ `g++-13-multilib`), CMake 3.28.3, Ninja 1.11.1,
Python 3.12.3, Conan 1.66.0 di venv. Perintah:

```bash
export PATH="$HOME/tools/dcc-venv/bin:$PATH"
export CONAN_CACERT_PATH="$HOME/tools/dcc-ca-bundle.pem"
./setup-build.sh --build --force-conan-openssl
```

Hasil: exit 0, 40/40 target, `discord-connector.so` ELF 32-bit
(belum di-strip), `.inc` tergenerate dari `discord-connector.inc.in`
dengan permukaan terkini **574 native + 83 forward** (master
`531c917`). Resep yang sama menghasilkan build lokal yang dipakai
QA live 22 Desember 2026 (open.mp 1.6.7 di bawah qemu-i386, lihat
[TESTING.md](TESTING.md) dan [QA-RESULTS.md](QA-RESULTS.md)).
Build Windows belum terverifikasi.
Build pertama ±12 menit (compile OpenSSL+fmt dari Conan); build berikutnya
inkremental jauh lebih cepat karena cache Conan di `~/.conan`.
