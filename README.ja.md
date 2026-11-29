# Negative Auto · Nikon Z8 カメラ内ネガ反転

[English](README.md) · [简体中文](README.zh-CN.md) · 日本語

カラーネガを撮影すると、Negative Auto が Z8 上で JPEG を解析し、未露光のフィルムベースからそのコマ専用の 33×33×33 の 3D LUT を生成します。カメラの「Select LUT」で読み込むと、ファインダーや背面モニターでポジ画像を確認しながら、LUT を適用した JPEG を撮影できます。ここまでの作業はすべてカメラ内で完結します。

**作者より。** まだ使い勝手のいいフィルム複写用の機材を持っていません。フィルムを平らにして、バックライトのムラを抑えるだけでも、毎回けっこう手間がかかります。カメラでポジ画像を確認できるようになって、パソコンに戻る手間は減りました。

## インストール

対象は、3D LUT 機能を備えた **Nikon Z8 C3.11 + Fenestra V71.7-r7** です。メモリーカードの `FENESTRA/` に `negative_auto.wlm` をコピーし、カメラを再起動します。セットアップメニューの **Fenestra → Plugin Manager** で確認できます。既存の `lut.wlm` は残してください。アップデート時は、同じフォルダーの `negative_auto.wlm` を上書きします。[WLM をダウンロード](https://github.com/Ackermancxy/z8-negative-auto/releases/latest/download/negative_auto.wlm) · [リリースノートとチェックサム](https://github.com/Ackermancxy/z8-negative-auto/releases/latest)

## カメラでの使い方

1. **静止画撮影メニュー → Select LUT** を **Off** にします。均一なバックライトでネガを撮影し、未露光のフィルムの縁も少し写してください。35 mm フィルムなら、パーフォレーションの列とその横のオレンジ色の細い帯を入れます。色空間は sRGB、記録形式は JPEG または RAW+JPEG を選びます。未露光のコマを別に撮る必要はありません。
2. **Negative Auto → サンプリング（取样调试）→ 最新の JPG を検出（检测最新 JPG）** を開きます。初期設定では両方のカードの DCIM フォルダーを検索し、対象のファイル名と検索、読み込み、デコード、解析の進捗を表示します。設定で A（CFexpress）または B（SD）を指定することもできます。
3. フィルムベースの RGB、サンプル数、濃度範囲を確認します。コントラストをソフト、標準、高コントラストから選び、**LUT を書き出す（写出 LUT）** を実行します。`NC1_XXXXXXXX.cube` のような名前で、「Select LUT」が使用するカードの `FENESTRA/LUTS/Negative-Auto/` に保存されます。
4. **静止画撮影メニュー → Select LUT → Negative-Auto** で生成したファイルを選び、ポジ画像を JPEG で撮影します。ネガ、光源、露出、ホワイトバランスが変わったら、再度解析して LUT を作成してください。

### LUT の管理

**Negative Auto → LUT 管理** でフォルダーとファイルを選び、**選択した LUT を削除（删除所选 LUT）** を開きます。確認画面にはファイル名が表示されます。Negative-Auto、ほかのカテゴリーフォルダー、FENESTRA の直下を閲覧でき、ページ切り替えと一覧の更新にも対応します。使用中のファイルを削除する前に「Select LUT」を **Off** にします。カードスロットを切り替えたときは、フォルダー一覧に戻ると更新されます。

### フィルムベースの検出

ベースライン JPEG を順次デコードし、解像度を落として色の統計を集計します。45 メガピクセルの画像全体をメモリーに展開する必要はありません。パーフォレーションの横に続くオレンジ色の帯を探し、穴やフィルムホルダー、周囲と色が大きく異なる範囲を除いて、残った範囲の平均を取ります。パーフォレーションが見つからない場合は縁から推定し、その旨を画面に表示します。判断材料が足りない場合は、フィルムの縁を多めに入れて撮り直してください。絵柄とフィルムベースの色が似ていると、縁からの推定を誤ることがあります。

測定したフィルムベースを濃度ゼロの基準とし、近似的な線形 RGB で透過率を相対光学濃度に変換します。NegPy のニュートラルな暗室プリントモデルを参考に、濃度測定と反転を固定小数点演算で実装しています。露出、ホワイトバランス、カメラ内 JPEG 処理は仕上がりに影響します。LUT は画面全体の色を変換するため、フィルムの縁を除きたい場合は構図で調整してください。カメラの LUT はプレビューと JPEG に適用され、NEF データはそのまま残ります。

## ソースからビルド

Linux に Git、Bash、Python 3、AArch64 対応の Clang と LLD を用意します。LLVM 21 でビルドを確認済みです。WLM 単体のビルドに Nikon のファームウェアイメージは不要です。

```sh
git clone https://github.com/Ackermancxy/z8-negative-auto.git
cd z8-negative-auto
git clone https://github.com/YCX81/fenestra-z8.git r7-sdk
git -C r7-sdk checkout --detach 8d18ee5be3dab774b69e6034f6c20e57435cd72e
./build-wlm
```

生成物は `build/negative_auto.wlm`、チェックサムとビルド情報は `build/module.json` にあります。`Z8_SDK` で同じリビジョンの書き込み可能な SDK、`Z8_PYTHON` で使用する Python を指定できます。ビルドスクリプトは SDK の `modules/negative_auto` にソースを配置します。

PC でテストする場合は Clang と Pillow を用意し、SDK の準備後に `./tests/run-workflow` を実行します。2 枚の合成ネガと、画面操作とカード読み書きのシミュレーションを使って、JPEG の検索、LUT の書き出しと削除を検証します。実際に撮影した 45 メガピクセルの JPEG でも同じ手順を確認しました。LUT 管理画面の実機確認は今後の予定です。

独自に作成したモジュールのソースは MIT ライセンスです。依存ライブラリや参考プロジェクトには、それぞれのライセンスが適用されます。[依存関係・クレジット・ライセンス](THIRD_PARTY_NOTICES.md)
