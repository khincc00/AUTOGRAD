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
data/reference_color.effect  Shader (match CIELAB + fine tuning)
cmake/Info.plist.in          Metadata bundle macOS
scripts/                     build.sh dan install.sh
tests/                       Smoke test headless (7 kasus)
```
