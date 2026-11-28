# zmk-config-bagel

自作キーボード bagel の ZMK ファームウェアの設定。GitHub Actions でビルドする。

- `config/bagel.keymap`：キーマップ（MAC / WIN / GAME を ADJUST で切り替える）
- `config/bagel.conf`：設定
- `boards/shields/bagel/`：基板の定義。bagel のリポジトリの `npm run zmk` が `ergogen/matrix.yaml` から作る（手で直さない）

## 書き込み

1. Actions の最新の実行から `firmware` をダウンロードして解凍する
2. XIAO を USB で PC につなぎ、リセットボタンを 2 回すばやく押す（または ADJUST の T / Y）。`XIAO-SENSE` などのドライブが出る
3. 左手には `bagel_left-xiao_ble__zmk-zmk.uf2`、右手には `bagel_right-xiao_ble__zmk-zmk.uf2` をドライブにコピーする

左右がつながらないときは、両方に `settings_reset-xiao_ble__zmk-zmk.uf2` を書き込んでから、もう一度それぞれのファームを書き込む。
