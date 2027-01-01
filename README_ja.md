# NetOptClient (Phase 1: 計測)

LeviLamina クライアント向け通信計測MOD。挙動は一切変えず、送受信パケットの種別・個数・バイト数を数えます。

## ビルド (GitHub Actions、推奨)
`.github/workflows/build.yml` 入り (公式テンプレート準拠、client のみ)。
GitHub に push するだけで windows-latest 上でビルドされ、成果物は
Actions の実行ページの Artifacts から `bin/` 一式をダウンロードできます。
手元の Windows に Visual Studio を入れる必要はありません。
公開リポジトリなら Actions は無料・無制限、非公開でも無料枠内なら使えます
(Windows ランナーは分数消費が2倍換算)。
バージョン表記を 0.0.0 にしないため、push 前に `git tag v0.1.0` を打って
タグも一緒に push してください。

## ビルド (Windows ローカル)
前提: Visual Studio 2022 C++ツール、LLVM (clang-cl)、xmake。

```powershell
.\scripts\build-windows.ps1
# 手動なら:
git tag v0.1.0
xmake f -y -p windows -a x64 -m release --target_type=client
xmake
```

成果物は `bin/` 配下。`netopt-client` フォルダ (DLL + manifest.json) をインスタンスの `mods/` に置きます。

## 使い方
- ゲーム内 `/netopt` で上位パケット種別を表示 (ログにも出力)
- 60秒ごとにログへサマリー (config.json の logIntervalSec、0で無効)
- 設定: `mods/netopt-client/config/config.json`
  - `useObserverHooks`: NetworkStatistics 経由の送受信+サイズ計測 (既定ON)
  - `useSenderHook`: LoopbackPacketSender::sendToServer の個数のみ計測 (既定OFF、比較用に別カウンタ)

## 未確認 (実機で確認)
- NetworkStatistics の observer がリモート接続 (Realms/BDS) でも呼ばれるか
- `/netopt` がサーバーへ漏れないか
- Wine (Mac LeviLauncher) 上でフックが効くか
