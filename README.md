# Context-aware IME — Prototype 0.1

文脈認識型日本語入力の最初の実装。既存IMEの変換操作を変えず、文脈を供給する仕組みと補完候補の生成を先に検証する。

## 現状

- JSON Lines 経由で、作業対象（ファイルパス）・読み・左側文脈を受け取る。
- 設定したディレクトリ名に応じてプロフィールを選択する。対象外の文書には前回のプロフィールを適用しない。
- プロフィールと左側文脈をローカル azookeyd に変換要求として送る。baseline を指定すると両方を外して比較できる。
- 現在のプロフィールの語彙に基づき、入力の末尾に追加する補完候補を返す。補完は変換とは別の処理であり、自動確定しない。
- 機密入力と申告されたリクエストを抑止する。永続的な入力履歴や外部ネットワーク通信は行わない。

Fcitx5の補完アドオンは、HazkeyなどのIMEと併用できる。対応アプリが提供するカーソル左側の文字列と手動で選んだプロフィールを使い、補完候補を候補一覧に表示する。Hazkeyの変換要求への文脈供給、インライン描画、エディタからの自動情報取得、動的辞書、LLM補完は未実装。補完辞書は手動設定であり、変換エンジンへ動的に投入されない。

## 実行

Python 3.10以降（標準ライブラリのみ）。依存パッケージ不要。

```sh
python3 -m unittest -v
python3 contextime.py --profiles examples/profiles.json
```

標準入力へ1行ずつ送信する。

```json
{"action":"complete","path":"/work/nixos/settings.nix","prefix":"設定は configuration","revision":1}
```

入力済みの文字列を変更せず、`append: ".nix"` を返す。revisionはフロントエンドが古い候補を破棄するための識別子で、呼び出し側で照合する。

### 実際の変換エンジンを接続する

[hyperenju/azookey-tools](https://github.com/hyperenju/azookey-tools) の azookeyd を別途ビルドする。プロトタイプでは同プロジェクトが文書化しているUnixソケットプロトコルを利用する。Hazkeyの内部プロトコルとは別物である。

azookeyd は自分のユーザー専用ディレクトリに配置したソケットで起動する。共有ディレクトリに公開しない。以下は環境に合わせてソケット・モデルの絶対パスを置き換える例（別途サーバーの起動とモデルの準備が必要）。

```sh
AZOOKEYD_SOCKET="$XDG_RUNTIME_DIR/azookeyd.sock" /path/to/azookeyd
# 別ターミナル:
python3 contextime.py --profiles examples/profiles.json \
  --socket "$XDG_RUNTIME_DIR/azookeyd.sock" --model /path/to/model.gguf
```

```json
{"action":"convert","path":"/work/electronics/report.md","reading":"きかん","left_context":"負帰還によって","revision":2}
{"action":"convert","path":"/work/electronics/report.md","reading":"きかん","left_context":"負帰還によって","baseline":true,"revision":3}
```

モデルを指定しない場合は通常のazooKey変換を要求する。バックエンド不在・接続エラー時には `backend_unavailable` を返し、変換結果を偽装しない。将来のFcitx5連携側では通常の変換に戻す処理が必要になる。

## テストと制約

単体テストはコンテキスト切り替え、ベースライン、補完、機密入力の抑止、バックエンド障害、プロトコルの分割受信を検証する。接続プロトコルのテストは模擬ソケットを用いる。実行環境にSwift/Zenzaiがなく、Unixソケットの作成も制限されているため、実デーモンによる変換品質および実機の応答性能は未検証。

Pythonは初期検証を依存なしで動かすための暫定選定。入力処理の統合時に実行形態・実装言語・IPCを再検討する。

## 次の実装

1. 実際のazookeydでコンテキストの有無を比較する。
2. Hazkeyの変換要求にプロフィールを渡す最小の改修を行う。azookeydが不要になるなら除去する。
3. Fcitx5のpreeditを使い、補完の表示・採用・破棄を試作する。
4. エディタが作業対象の変更を通知するインターフェースを追加する。機密入力の前段での遮断、フォーカス／revisionの検証を実装する。

既存のコンセプトは `docs/concept.md` を参照。
