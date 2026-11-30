# Reference Color Match (OBS filter)

Filter video untuk OBS Studio yang mencocokkan warna dan tone kamera ke foto referensi, lalu bisa disempurnakan dengan slider manual.

## Cara kerja

- **Auto-match**: mean dan standar deviasi di ruang warna CIELAB disamakan dengan foto referensi (transfer warna Reinhard).
- Statistik kamera diukur terus-menerus dari sampel 64×36 di GPU, lalu di-smooth agar tidak berkedip.
- **Fine tuning**: diterapkan setelah match. Semua kontrol default-nya netral, jadi filter tidak mengubah apa pun sampai kamu menggeser slider.

## Kontrol

| Kontrol | Fungsi |
|---|---|
| Reference image | Foto referensi (JPG, PNG, HEIC, TIFF, WebP, BMP) |
| Auto-match to reference | Nyalakan/matikan auto-match |
| Match strength | Seberapa kuat frame mengikuti referensi (0–100%) |
| Adaptation speed | Seberapa cepat match menyesuaikan perubahan pencahayaan kamera |
| Brightness | Menggeser kecerahan keseluruhan |
| Contrast | Kontras di sekitar abu-abu tengah |
| Highlights / Shadows | Mengangkat atau menurunkan area terang dan gelap |
| Black level / White level | Titik hitam dan putih (levels) |
| Gamma | Kecerahan midtone |
| Saturation | 0% = hitam putih, 100% = normal, 200% = sangat jenuh |
| Vibrance | Menambah saturasi terutama pada warna yang pucat |
| Temperature | Dingin (biru) ↔ hangat (oranye) |
| Tint | Hijau ↔ magenta |

## Build

Syarat: macOS (diuji di Apple Silicon, OBS 33.0.1), Xcode Command Line Tools, CMake (`brew install cmake`).

```bash
# Header libobs dan simde (dependensi header-only). Dijalankan sekali.
git clone --depth 1 --branch 33.0.1 https://github.com/obsproject/obs-studio.git third_party/obs-studio
git clone --depth 1 https://github.com/simd-everywhere/simde.git third_party/simde

./scripts/build.sh      # hasil: build/obs-reference-color.plugin
./scripts/install.sh    # salin ke ~/Library/Application Support/obs-studio/plugins/
```

Setelah itu restart OBS, lalu tambahkan filter di **Source → Filters → + → Reference Color Match**.

## Versi Lua (satu file, Windows dan macOS)

`lua/reference_color.lua` adalah versi script OBS dari filter yang sama. Tidak ada DLL dan tidak perlu installer, jadi satu file ini berlaku untuk Windows dan macOS.

1. Salin `reference_color.lua` ke folder mana pun.
2. Di OBS buka **Tools → Scripts → +**, lalu pilih file itu.
3. Tambahkan filter di **Source → Filters → + → Reference Color Match (Lua)**.

Perbedaannya:
- Versi Lua memakai id filter `reference_color_lua`, jadi bisa dipasang berdampingan dengan versi C tanpa bentrok.
- Statistik dihitung di GPU, dengan pendekatan sampling yang berbeda dari versi C. Hasil uji sintetis sama, tetapi hasil di foto kamera asli perlu dicek langsung.
- Script harus dibuka lagi di **Tools → Scripts** setiap kali OBS dijalankan, kecuali sudah ada di daftar.
- Format referensi mengikuti loader gambar OBS (JPG, PNG, BMP, TGA, GIF, PSD). HEIC dan WebP tidak didukung.
- Diuji headless di macOS dengan OBS 33.0.1 (`tests/run_smoke_test.sh`, bagian Lua). Belum diuji di Windows.

## Windows

Installer dibuat otomatis oleh GitHub Actions (`.github/workflows/windows.yml`), tidak perlu PC Windows untuk build.

1. Buka tab **Actions** di repo, pilih run terbaru **Windows build**.
2. Unduh artifact **reference-color-match-windows**:
   - `ReferenceColorMatch-Setup-win64.exe`: installer (meminta izin admin, memasang ke `%ProgramData%\obs-studio\plugins\obs-reference-color\`).
   - `ReferenceColorMatch-win64-portable.zip`: isi plugin saja, untuk dipasang manual.
3. Jalankan installer, lalu restart OBS dan tambahkan filter **Reference Color Match**.

Yang diverifikasi di CI: build DLL, export plugin, decode gambar referensi (stb_image dan path UTF-8), pembuatan installer, serta install dan uninstall secara silent.

Batasan Windows:
- Format referensi di Windows: JPG, PNG, BMP, TGA, GIF, PSD. HEIC dan WebP tidak didukung di Windows.
- Smoke test pixel (`tests\run_smoke_test.ps1`) belum lulus di CI, karena runner GitHub tidak punya GPU dan OBS 33.0.1 gagal inisialisasi video di adapter software. Perlu dijalankan di PC Windows dengan GPU dan OBS terpasang.

## Uji

```bash
./tests/run_smoke_test.sh
```

Menjalankan libobs dari OBS.app secara headless dan memeriksa piksel frame untuk tujuh kasus: identitas tanpa referensi, transfer warna, brightness, saturation 0, temperature, dan transfer mean/std pada highlight dan gradient dua-tone. Setiap kasus punya nilai yang diharapkan dan gagal jika meleset. Butuh OBS.app terpasang di `/Applications`.

## Batasan

- Transfer warna bersifat global: ia mencocokkan warna dan tone keseluruhan, bukan gaya lokal. Hasilnya paling bagus kalau pencahayaan dan konten referensi tidak terlalu jauh dari kamera.
- Statistik kamera diambil dari sampel 64×36, sehingga detail kecil tidak ikut terhitung.
- Warna kulit bisa bergeser. Turunkan **Match strength** kalau itu mengganggu.
- Hanya macOS. Versi Windows/Linux memerlukan build terpisah.
- Uji otomatis memakai warna solid dan gradient sintetis. Hasil pada foto kamera asli perlu dicek langsung di OBS.

## Struktur

```
src/reference_color.c        Logika filter (pengukuran, settings, render)
lua/reference_color.lua      Versi script Lua (satu file, tanpa DLL)
data/reference_color.effect  Shader (match CIELAB + fine tuning)
cmake/Info.plist.in          Metadata bundle macOS
scripts/                     build.sh, install.sh, package_mac.sh
installer/                   Skrip Inno Setup untuk Windows
.github/workflows/           CI Windows (build, test, installer)
tests/                       Smoke test headless (7 kasus) dan decode test referensi
```
