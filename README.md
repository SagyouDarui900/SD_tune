# SD-Tune

[日本語](README.md) | [English](README.en.md)

入力音声のピッチを検出し、指定したスケールまたは MIDI ノートに合わせて音程を補正する 64-bit VST3 プラグインです。ピッチ補正に加えて、独立した 2 系統のハーモニー生成とフォルマントシフト機能を備えています。

- **フォーマット**: VST3 (64-bit)
- **対応 OS**: Windows 10 / Windows 11 (x64)
- **フレームワーク**: JUCE 8 (C++20)
- **バージョン**: 1.0.8
- **ライセンス**: MIT License（本体ソースコード）

## 主な機能

- **YIN ピッチ検出と有声音ゲート**
  - サンプルレートに応じて自動デシメーション（`44.1 / 48 kHz`: 1、`88.2 / 96 kHz`: 2、`192 kHz`: 4）を行い、放物線補間およびオクターブ連続性ヒステリシス（`±12 st ± 80 cent`）を適用してピッチを検出します。
  - ホストのバッファサイズに依存しない固定 `2.0 ms` ホップ周期で `65.0 Hz〜1400.0 Hz`（C2〜F6）の範囲を解析します。
  - RMS（`-58.0 dBFS` 以上）、CMNDF（`0.30` 以下）、4 kHz 以上高域エネルギー比（`0.55` 以下）、ZCR（`0.35` 以下）の指標により無声音や歯擦音を判定し、非有声音区間ではピッチホールドおよび `3.0 ms` の原音クロスフェード（Tone 2 ミュート）を実行します。
- **ターゲット音高の決定とビブラート制御**
  - `To MIDI`（モノフォニック・ラストノート優先）→ `To MIDI + MIDI Chord` → `To Scale`（12 音スイッチ / スケールプリセット）→ `Thru` の優先順位で目標音高を決定します。
  - 無声音が `50 ms` 継続した場合、IIR 状態と EPOCH 追跡を同時にリセットします。
  - `6.0 Hz` の 1 次ローパスフィルタによるビブラート分離（`Nuance`）、IIR ポルタメント（`Tune Speed`、`0〜150 ms`）、および `Amount` による補正量の調整に対応しています。
- **デュアル・ピーク同期 TD-PSOLA エンジン**
  - デシメーション前のネイティブレートで EPOCH を追跡し、高サンプルレート時の時間量子化ジッターを抑えます。
  - 補正後の共通ピッチを基準として、Tone 1 と Tone 2 のそれぞれに独立した Transpose、Fine、Formant Shift、Formant Preserve（`Presv`）、Level、等パワー Pan を適用します（4 点 3 次 Catmull-Rom 補間および正規化 OLA）。
- **固定レイテンシ補償（PDC）と出力保護**
  - すべてのサンプルレートで固定 `16.0 ms` の先読み PDC（`706 / 768 / 1411 / 1536 / 3072` サンプル）をホストへ通知し、Tone 1、Tone 2、Bypass の位相・時間を同期します。
  - ホストのバイパス時も `processBlockBypassed()` が入力を `16.0 ms` 遅らせて出力し、遅延量を維持します。バイパス中はピッチ検出、PSOLA、リミッターは実行しません。
  - 出力段にゼロレイテンシの 2 段安全保護リミッター（`-0.3 dBFS` ソフトニー IIR および `0.0 dBFS` ハードクランプ）を備えています。
- **リアルタイム処理とユーザーインターフェース**
  - `processBlock()` 内で動的メモリ確保を行わないロックフリー実装です（`juce::AbstractFifo` による `8.0 ms` 間隔のパケット転送）。
  - アスペクト比固定（`16:10`）のリサイズに対応し（基準 `960 × 600 px`）、画面は Light / Orange の固定パレットです。テーマ切替はありません。表示フォントは Audiowide と Share Tech Mono です。
  - 自動スクロール対応のミニ鍵盤、`160` 点（`1.28 s`）のピッチ軌跡スコープ、およびデチューンメーター（`-50 cent〜+50 cent`）を表示します。
  - ヘッダの `A` / `B` ボタンで 2 つの設定スロットを比較できます。クリックでスロットを切り替え、右クリックで現在のスロットをもう一方のスロットへコピーします。切り替えはホストへのオートメーション通知を行いません。

## 用語説明

- **YIN アルゴリズム**: 音声信号の自己相関関数と差分関数を用いて基本周波数（ピッチ）を推定する手法です。
- **CMNDF (Cumulative Mean Normalized Difference Function)**: YIN アルゴリズム内で計算される累積平均正規化差分関数で、値が小さいほど入力信号の周期性が高い（有声音である）ことを示します。
- **ZCR (Zero-Crossing Rate)**: 一定時間内に音声波形が振幅ゼロの軸を交差する回数です。歯擦音やノイズ成分が多い無声音では値が高くなります。
- **TD-PSOLA (Time-Domain Pitch Synchronous Overlap-Add)**: 音声波形のピッチ周期（EPOCH）に同期して切り出した短時間窓を、目標ピッチの間隔で重ね合わせることで音程やフォルマントを変換する時間領域の信号処理方式です。
- **フォルマント (Formant)**: 声道の共鳴によって生じる周波数スペクトルのピーク特性です。フォルマントを保持（Preserve）すると、音程を変えても元の声質が維持されます。
- **PDC (Plugin Delay Compensation)**: プラグイン内部の先読み処理などで発生する音声の遅延時間を DAW へ通知し、他トラックとの再生タイミングを合わせる機能です。
- **EPOCH**: 音声波形の 1 ピッチ周期の開始位置です。TD-PSOLA ではこの位置に同期して波形を切り出します。
- **A/B スロット**: 2 つのパラメータ設定を保持する領域です。A と B を切り替えて設定を比較できます。

## 操作方法

1. 上部の `SCALE PRESET` ボタンまたは 12 音の音名スイッチで、補正先として許可するスケール音を指定します。MIDI ノートで音程を指定する場合は `To MIDI`（単音）または `MIDI Chord`（和音）を有効にします。
2. `Tune Speed`、`Nuance`、`Amount` で補正の追従速度・ビブラートの保持量・全体の適用量を調整します。
3. `Tone 1` / `Tone 2` セクションで、各ボイスの音量（`Level`）、定位（`Pan`）、音程シフト（`Trans` / `Fine`）、フォルマントシフト（`Shift`）、およびフォルマント保持（`Presv`）を設定します。

### 画面操作

| 操作 | 動作 |
| :--- | :--- |
| ドラッグ・マウスホイール | パラメータ値の変更 |
| ダブルクリック | パラメータを初期値へ戻す |
| `Alt` + クリック / `Shift` + ダブルクリック | 数値のキーボード入力 |
| ヘッダの `A` / `B` ボタン（クリック） | A/B スロットの切り替え |
| ヘッダの `A` / `B` ボタン（右クリック） | 現在のスロットをもう一方のスロットへコピー |
| ウィンドウ右下隅のドラッグ | アスペクト比（`16:10`）を保持したリサイズ |

## パラメータ一覧

すべてのパラメータは DAW のオートメーションおよびプロジェクト保存に対応しています。

| パラメータ ID | 表示名 | 範囲 / 選択肢 | 初期値 | 説明 |
| :--- | :--- | :--- | :--- | :--- |
| `tune_speed` | Tune Speed | `0.0 〜 100.0 %` | `85.0 %` | ピッチ補正の追従速度（ポルタメント時間 `0〜150 ms` に対応） |
| `nuance` | Nuance | `0.0 〜 100.0 %` | `80.0 %` | 6.0 Hz LPF で抽出したビブラート成分の補正抑制量 |
| `amount` | Amount | `0.0 〜 100.0 %` | `100.0 %` | 検出ピッチに対する補正ターゲットの適用比率 |
| `calib` | Calib | `430.0 〜 450.0 Hz` | `440.0 Hz` | 基準音 A4 の周波数 |
| `tune_scale` | To Scale | `Off` / `On` | `On` | 12 音スケール設定へのスナップを有効化 |
| `tune_midi` | To MIDI | `Off` / `On` | `Off` | 入力 MIDI ノート（単音・ラストノート優先）への補正を有効化 |
| `tune_chord` | MIDI Chord | `Off` / `On` | `Off` | 入力中の複数 MIDI ノート（和音）へのスナップを有効化 |
| `scale_c` 〜 `scale_b` | Scale C 〜 B | `Off` / `On` | `On`（全音） | `To Scale` 時に許可する 12 音の各音名スイッチ |
| `master_vol` | Master Vol | `-24.0 〜 +12.0 dB` | `0.0 dB` | 最終出力音量 |
| `byp_level` | Bypass Level | `-60.0 〜 +6.0 dB` | `-60.0 dB` | 未補正原音（Bypass 経路）の出力レベル |
| `byp_pan` | Bypass Pan | `-100.0 〜 +100.0 %` | `0.0 %` | 未補正原音（Bypass 経路）の左右定位 |
| `t1_level` | Tone 1 Level | `-60.0 〜 +6.0 dB` | `0.0 dB` | Tone 1 の出力レベル |
| `t1_pan` | Tone 1 Pan | `-100.0 〜 +100.0 %` | `0.0 %` | Tone 1 の左右定位 |
| `t1_trans` | Tone 1 Trans | `-12 〜 +12 st` | `0 st` | Tone 1 の半音単位トランスポーズ |
| `t1_fine` | Tone 1 Fine | `-100.0 〜 +100.0 cent` | `0.0 cent` | Tone 1 のセント単位微調整 |
| `t1_shift` | Tone 1 Shift | `-12.0 〜 +12.0 st` | `0.0 st` | Tone 1 のフォルマントシフト量 |
| `t1_presv` | Tone 1 Presv | `Off` / `On` | `On` | Tone 1 のフォルマント保持の有効化 |
| `t2_level` | Tone 2 Level | `-60.0 〜 +6.0 dB` | `-60.0 dB` | Tone 2 の出力レベル |
| `t2_pan` | Tone 2 Pan | `-100.0 〜 +100.0 %` | `0.0 %` | Tone 2 の左右定位 |
| `t2_trans` | Tone 2 Trans | `-12 〜 +12 st` | `0 st` | Tone 2 の半音単位トランスポーズ |
| `t2_fine` | Tone 2 Fine | `-100.0 〜 +100.0 cent` | `0.0 cent` | Tone 2 のセント単位微調整 |
| `t2_shift` | Tone 2 Shift | `-12.0 〜 +12.0 st` | `0.0 st` | Tone 2 のフォルマントシフト量 |
| `t2_presv` | Tone 2 Presv | `Off` / `On` | `On` | Tone 2 のフォルマント保持の有効化 |

## プリセット一覧

| # | プリセット名 | 設定概要 |
| :---: | :--- | :--- |
| 1 | `INIT` | クロマティック補正の標準設定（`Speed 85%`, `Nuance 80%`, `Amount 100%`） |
| 2 | `KEROVEE HARD` | 追従速度とニュアンス抑圧を最大にした階段状ピッチ補正（`Speed 100%`, `Nuance 100%`） |
| 3 | `NATURAL VOCAL` | ビブラートを残す補正設定（`Speed 45%`, `Nuance 30%`, `Amount 85%`） |
| 4 | `OCTAVE DOUBLE` | Tone 1 の本体に Tone 2 の `-12 st` フォルマント保持オクターブ音（`-6.0 dB`）を重ねる設定 |
| 5 | `3RD HARMONY` | Tone 1（`Pan -20%`）に Tone 2 の `+4 st` 長 3 度ハーモニー（`Level -4.5 dB`, `Pan +20%`, `Shift +1.5 st`）を加える設定 |
| 6 | `FORMANT SHIFT` | `+5 st` のピッチシフトと `Presv OFF` によるフォルマント連動の音色変換設定 |

## インストールとビルド

### インストール

#### インストーラー版（推奨）

1. GitHub の Releases ページから `SD-Tune-v1.0.8-win64-setup.exe` をダウンロードして実行します。
2. インストーラーが `SD-Tune.vst3` を次のディレクトリに配置します。
   ```text
   C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3
   ```
   Windows SmartScreen の警告が表示された場合は、「詳細情報」を選択してから「実行」を選択します。
3. DAW を起動し、VST3 プラグインの再スキャンを実行します。

#### ZIP 版（手動配置）

1. GitHub の Releases ページから `SD-Tune-v1.0.8-win64-vst3.zip` をダウンロードします。
2. zip を展開し、`SD-Tune.vst3` フォルダを次のディレクトリに配置します。
   ```text
   C:\Program Files\Common Files\VST3\SD-Tune.vst3
   ```
   `SD-Audio` サブフォルダ（`C:\Program Files\Common Files\VST3\SD-Audio\SD-Tune.vst3`）へ配置してもかまいません。
3. DAW を起動し、VST3 プラグインの再スキャンを実行します。

### ビルド手順（Windows x64）

必要環境: Windows 10 / 11 (x64)、CMake 3.22 以上、Visual Studio 2022（C++ デスクトップ開発ワークロード）

```powershell
# 1. サブモジュール（JUCE）を含めてクローン
git clone --recurse-submodules https://github.com/SagyouDarui900/SD-tune.git
cd SD-tune

# 2. CMake 構成
cmake -S . -B build -G "Visual Studio 17 2022" -A x64

# 3. Release ビルド
cmake --build build --config Release -- /nr:false /m:1
```

> `/nr:false /m:1` は Visual Studio 2022 Build Tools 環境での MSBuild ノード再利用による待機状態を回避するためのオプションです。

ビルド成果物は `build/SDTune_artefacts/Release/VST3/SD-Tune.vst3` に出力されます。

### テスト

```powershell
ctest --test-dir build -C Release --output-on-failure
```

- `PitchDetectorTest`: YIN ピッチ検出および有声音ゲートの単体テスト
- `PsolaVoiceTest`: TD-PSOLA ボイスのピッチ・フォルマント変換テスト
- `TargetResolverTest`: ターゲット音高優先順位チェーンのテスト
- `IntegrationTest`: プロセッサ全体のエンドツーエンド統合テスト

### CI

GitHub Actions は `main` への push と pull request でビルドとテストを実行します。タグ `v*` の push では Windows ビルドとテストを実行し、Release を作成します。ワークフローは `.github/workflows/ci.yml` と `.github/workflows/release.yml` です。

## ディレクトリ構成

```text
SD-tune/
├── CMakeLists.txt
├── LICENSE
├── Resources/
│   └── Fonts/               # Audiowide、Share Tech Mono フォント (SIL OFL 1.1)
├── Source/
│   ├── PluginEditor.*       # GUI エディタ
│   ├── PluginProcessor.*    # オーディオプロセッサ・APVTS・FIFO
│   ├── dsp/
│   │   ├── DcBlocker.h
│   │   ├── FactoryPresets.h
│   │   ├── PitchDetector.h
│   │   ├── PsolaVoice.h
│   │   ├── SafetyLimiter.h
│   │   ├── ScalePresets.h
│   │   └── TargetResolver.h
│   └── ui/
│       ├── PitchVisualizer.h
│       └── RetroLookAndFeel.h
├── Tests/
│   ├── IntegrationTest.cpp
│   ├── PitchDetectorTest.cpp
│   ├── PsolaVoiceTest.cpp
│   └── TargetResolverTest.cpp
├── .github/
│   └── workflows/
│       ├── ci.yml
│       └── release.yml
├── installer/
│   └── SD-Tune.iss          # Windows インストーラー (Inno Setup)
└── JUCE/                    # git サブモジュール (JUCE 8)
```

## ライセンス

- **本体ソースコード**: MIT License（[LICENSE](LICENSE)、Copyright (c) 2026 SD-Audio）
- **組み込みフォント**: SIL Open Font License 1.1（`Resources/Fonts/Audiowide-OFL.txt`、`Resources/Fonts/ShareTechMono-OFL.txt`）
- **JUCE 8**: [JUCE ライセンス条項](https://juce.com/juce-8-licence/) に準拠
