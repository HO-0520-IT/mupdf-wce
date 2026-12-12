# MuPDF 1.28.6 の CE 向けローカルパッチ

`build-ce.sh` はこのディレクトリの `*.patch` を `$SRC` に対して
`patch -p1 -N --forward` で適用する（既に適用済みなら skip）。

## 0001-fitz-random-wincrypt.patch

`source/fitz/random.c` に `<wincrypt.h>` を追加する。

- 理由: WinCE/cegcc の `windows.h` は `HCRYPTPROV` /
  `CryptAcquireContextA` を宣言しない。MuPDF の `_WIN32` 分岐は
  `CryptGenRandom` を使うため、明示 include が必要。
- これは MuPDF の想定（Windows では wincrypt を include する）に対する
  CE ヘッダの欠落を補うもので、アプリ固有の変更ではない。

## 0002-fitz-load-jpx-reduced-resolution-fallback.patch

`source/fitz/load-jpx.c` に、フル解像度デコード失敗時の
**1/2 → 1/4 縮小解像度フォールバック**を追加する。

- 理由: marvera の CMYK JPX（1404x2006）は openjpeg が成分ごとに
  `OPJ_INT32` を確保し、約 45 MiB を要求する。CE の空きが約 40 MiB のため
  フル解像度は失敗する。1/2 は約 11 MiB、1/4 は約 2.8 MiB。
- メモリに余裕がある環境では従来どおりフル解像度で成功し、
  フォールバックは発動しない。
- デコード結果は MuPDF の store に保持される。アプリ側は store を
  16 MiB に広げ、帯域ごとの再デコードを避ける（`mupdf_renderer.cpp`）。
- 既定のメモリ予算は `FZ_JPX_MEM_BUDGET`（16MiB）。`opj_read_header` 後に
  `comps*w*h*4` を見積もり、予算に収まる最小 factor（full/1/2/1/4）を選ぶ。
  表示解像度が小さい場合は full を避け、デコード時間とメモリを削減する。
- テスト用フック: `-DFZ_JPX_TEST_FORCE_REDUCE=<n>`、
  `-DFZ_JPX_DISABLE_FALLBACK=1`（既定では不活性）。
- 診断用 `-DFZ_JPX_TIMING=1` で `fz_warn` に
  `jpx timing factor=<0/1/2> ok=<0/1> ms=<n>` を出す。
  `build-jpx-variant.sh` で `load-jpx.o` だけ差し替えた比較用 lib を作れる
  （製品 lib は変更しない）。

## 0003-openjpeg-generated-config-include.patch

`thirdparty/openjpeg/src/lib/openjp2/opj_includes.h` と `cio.h` の
`#include "opj_config_private.h"` を `<...>` に変える。

- 理由: 上流 openjpeg は `opj_config_private.h` を CMake がビルドディレクトリに
  生成する。MuPDF 同梱のソースには「全 OPJ_HAVE_* がコメントアウトされた」
  生成済みファイルがあり、引用符 include では `-I` より常にそれが優先される。
- 山括弧にすることで、`build-scripts/openjpeg/` の cegcc 用生成ヘッダ
  （`opj_config_private.h`）を `-I` で先に拾える。MuPDF の make は
  `-I.../openjp2` を渡すので同梱ファイルも従来どおり見つかる。
- 生成元: `build-scripts/openjpeg/gen-opj-config.sh` +
  `opj_config_private.h.in` + `cegcc.vars`。
- `build-ce.sh` の `ar rcsD` は deterministic archive のため。同じソースから
  同じ `libmupdf.a` の md5 になるようにする（再現性）。

## openjpeg のビルド設定

`build-ce.sh` の `OPENJPEG_DEFS` は MuPDF の `Makelists` に合わせる:

```
-DOPJ_STATIC -DMUTEX_pthread=0
```

`-DOPJ_HAVE_*` はコマンドラインではなく、`build-scripts/openjpeg/
opj_config_private.h`（`0003` で優先させる生成ヘッダ）から供給する。
`OPJ_STATIC` は Windows の `__declspec(dllimport)` / `__stdcall` を避けるため。
`opj_malloc.c` / `opj_clock.c` は MuPDF 側の `fz_opj_*` と重複するため
コンパイル対象から外す。これはソースパッチではなくビルド設定の修正。

## cefix

`cefix/` は cegcc sysroot の `wctype.h` / `ctype.h` / `errno.h` の
CE 差分を吸収するヘッダ/小さな C ファイル。ツールチェーン自体は
変更せず、`-idirafter cefix` / `-include cefix/cefix.h` で使う。
詳細は `cefix/cefix.h` のコメントを参照。

## 0004-fitz-load-jpx-size-hint.patch

`source/fitz/image.c` が `fz_load_jpx_w(ctx, data, len, w, h, defcs)` を呼び、
現在のビューポート/タイルに必要な画素サイズを JPX デコーダへ渡す。

- `fz_load_jpx_w` を追加し、`fz_load_jpx` はサイズヒントなしのラッパーとして残す。
- `image.c` はタイル出力サイズではなく **画像全体の表示サイズ**を subarea から
  逆算して渡す（例: 772x60 の帯域 → 816x1166 の画像全体）。これで帯域ごとに
  factor が変わらない。
- `load-jpx.c` は `full` と要求 `(w,h)` から最小の縮小 factor を計算し、
  メモリ予算 `FZ_JPX_MEM_BUDGET` と併用する（大きい方）。
  - 100% 表示（816px）→ 1/2（702px）
  - 500% 要求（4080px）→ 要求としては full だが、予算 16MiB では 1/2
- `full` が予算内なら full のまま。強制 1/4 は `FZ_JPX_TEST_FORCE_REDUCE=2`。
- 診断時は `jpx size full=... requested=... factor=... required=...` を出す。

- 診断 `-DFZ_JPX_NO_DRAW=1` は `fz_load_jpx_w` から 1x1 の白タイルを返し、
  画像以外のページ描画コストを測る（製品では未定義）。

## 0006-fitz-jpx-reduced-decode-geometry.patch（0002/0004 とセット必須）

縮小解像度デコードの**幾何契約**を守る修正。0004 単体では、縮小デコードで
返るピクスマップが要求サイズと一致せず、**画像が半分サイズ + 黒**で描かれる。

- 縮小デコードで成分が小さく返ってきたら、小さいピクスマップにコピーしてから
  `fz_scale_pixmap` で**フル画像サイズへ拡大**して返す。`image.c` は
  `image->w/h` を基準にタイル幾何（subarea, ctm）を決めるため、小さい
  ピクスマップを返すと画像が半分サイズで描かれる。
- 判定は `factor_used` ではなく**実際の成分サイズ**で行う。0002 の
  `factor_used` は要求値で上書きされる箇所があり、実際のデコード倍率と
  ずれる（これが「半分 + 黒」の原因）。
- 縮小の選択も「縮小後も要求サイズ以上になる場合だけ」に変更。

検証（Linux, marvera 1ページ, 右半分=写真の平均輝度）:

| 構成 | 50% | 100% |
|---|---:|---:|
| パッチ無し | 223.6 | 224.8 |
| 0002 + 0004（0006 無し） | 112.4（半分+黒） | 114.2（黒） |
| 0002 + 0004 + 0006 | **223.6** | **224.8** |

ジオメトリは `mupdf/diag/geomcheck.c` で常時チェックできる
（画像ごとに `image->w/h` とデコード結果の pixmap サイズを比較し、
フル解像度デコードとの画素差・PSNR も出す）。

## 0007-openjpeg-dwt-fixed-point.patch

9/7 IDWT を Q8 固定小数点で計算する（`FZ_OPJ_DWT_FIXED` + `__arm__` ガード、
未定義なら従来の float = C フォールバック）。1 次元パスごとに作業配列を
int32 に変換し、step1/step2 を整数（定数 Q16、積は int64）で実行して戻す。
`build-ce.sh` が openjpeg にだけ `-DFZ_OPJ_DWT_FIXED=1` を渡す。

誤差（Linux, marvera obj 45, 8bit 成分）: **全成分で最大 1 LSB**、
PSNR 51.8〜66.0 dB。ページ描画では 50% PSNR 57.9 dB / 100% 57.5 dB、
±4 LSB を超えるのは 0.003〜0.013% の画素のみ。

## 0008-fitz-jpx-l2factor-report.patch

縮小デコード結果をフルサイズへ拡大するのをやめ、**捨てた解像度段数を
`*l2factor` で報告**する（`fz_load_jpx_w2` 追加）。MuPDF はタイルを
「すでに間引かれている」と扱うので、二重 subsample もフルサイズ拡大も不要。
あわせて 0002 の `factor_used = factor;`（要求値による上書き）を削除。
拡大コードは `FZ_JPX_SCALE_UP` 定義時のみ（既定オフ）。

Linux 検証: 輝度 223.8/225.3（パッチ無し 223.6/224.8）、geomcheck OK、
コールド 50% 176.2 ms / 100% 253.2 ms（拡大ありは 240.7 / 416.5 ms）。

## 0022-fitz-convert-cmyk-slut-asm.patch

`source/fitz/fitz-asm/fz_slut_arm.S` を追加し、`fz_convert_cmyk_slut()` の
行ループを `fz_slut_row_arm()` に差し替えられるようにする。

- 既定の `libmupdf.a` は C のままで、**ループは変更前と同一のインライン実装**
  （`fz_slut_row_c()` は `FZ_CONVERT_ASM` ビルドにだけ存在する参照/フォールバック）。
  生成コードが変わっていないことは、製品フラグでのプリプロセス結果が変更前と
  一致し、`pixmap.o` の `.text`/`.rdata` が既知の良好な lib (b180a383) と
  バイト一致することで確認済み。asm を使うのは `libmupdf_asm.a` のみで、
  `ce.mk` が `pixmap.o` を `-DFZ_CONVERT_ASM=1` で作り直して差し替える。
- アルゴリズムは C と同一（段ごとの `+128 >>8`、K 面ブレンドの切り捨て除算 85）。
  速度のための違いは 2 点だけ:
  - C/M/Y の 3 段階補間を **K 面 2 枚 (klo, klo+1) の 16bit 2 レーン**に
    パッキングする。重みは両面で共通なので `mul`/`mla` が半分（42→21 回）に
    なる。レーン間の桁上がりは「1 バイト×重み ≦ 255*256」で起きない。
    段の `>>8` で上位レーンが bits24..31 に落ちるので、次の段の前に
    `bic #0xFF00` で中間の残りを消す。
  - 除算 85 は `(|x|*49345)>>22`（|x| ≦ 21462 で厳密）。符号は `adds` の N。
- K 面は 5 面確保し（`FZ_CONVERT_ASM` 時のみ +2187 バイト）、`b1 = b0+2187` を
  無条件に読めるようにする。C 側は従来どおり 4 面＋条件分岐で結果は同一。
- `FZ_CONVERT_ASM` では初回の LUT 構築時に C 参照と asm に同じ 4×4096 px を
  流し、`slut asm selftest mismatches=N maxdiff=D` を `fz_warn` で出す
  （bgr×alpha の 4 通り）。不一致は許容誤差ではなくバグ。
- ソース alpha を捨てる場合（sstep 5 / dstep 3）だけ C にフォールバックする。
- `FZ_JPX_TIMING` では行ループだけを計測して
  `slut row loop 794x561 asm=1 ms=N`（C なら `asm=0`）を出す。
  `img lut … ms=` は pixmap 確保を含み、`draw group convert … ms=` は
  end_group 全体なので、速くなったかはこの行で判定する。
- 計測用ライブラリ: `build-scripts/build-ce-timing.sh` が
  `libmupdf_timing.a` と同じビルドから `libmupdf_asm_timing.a`
  （pixmap.o だけ `FZ_CONVERT_ASM` 版＋カーネル）も作る。他のメンバは同一。
- 検証（Linux, qemu-arm + 同一 .S）: C 参照と **0 不一致**（約 70 万画素・
  4 通り、K 面境界 84/85/86/169/170/171/254/255 と C/M/Y 全 256 値を含む）。
  命令数 240/px（C 379/px）、mul/mla 48/px（C 87/px）。
