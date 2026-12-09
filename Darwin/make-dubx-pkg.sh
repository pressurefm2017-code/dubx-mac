#!/usr/bin/env bash
# Puts the DUBX component packages (dubx-arm64.pkg and/or dubx-x86_64.pkg)
# into ONE installer package. The installer picks the build that matches the Mac:
# Apple silicon gets arm64, Intel gets x86_64.
#   make-dubx-pkg.sh VERSION COMPONENT_DIR OUTPUT.pkg
set -euo pipefail
VERSION="$1"; COMP="$2"; OUT="$3"
WORK="$(mktemp -d)"
RES="$WORK/resources"; mkdir -p "$RES"

have_arm=0; have_intel=0
[ -f "$COMP/dubx-arm64.pkg" ] && have_arm=1
[ -f "$COMP/dubx-x86_64.pkg" ] && have_intel=1
[ $have_arm = 1 ] || [ $have_intel = 1 ] || { echo "no component packages in $COMP" >&2; exit 1; }

hosts=""; lines=""; choices=""
if [ $have_arm = 1 ]; then
  hosts="arm64"
  lines="$lines<line choice=\"dubx_arm64\"/>"
  choices="$choices
  <choice id=\"dubx_arm64\" title=\"DUBX (Apple silicon)\" visible=\"false\" selected=\"dubx_is_arm()\">
    <pkg-ref id=\"com.ea8dub.dubx.arm64\"/>
  </choice>
  <pkg-ref id=\"com.ea8dub.dubx.arm64\">dubx-arm64.pkg</pkg-ref>"
fi
if [ $have_intel = 1 ]; then
  hosts="${hosts:+$hosts,}x86_64"
  lines="$lines<line choice=\"dubx_x86_64\"/>"
  choices="$choices
  <choice id=\"dubx_x86_64\" title=\"DUBX (Intel)\" visible=\"false\" selected=\"!dubx_is_arm()\">
    <pkg-ref id=\"com.ea8dub.dubx.x86_64\"/>
  </choice>
  <pkg-ref id=\"com.ea8dub.dubx.x86_64\">dubx-x86_64.pkg</pkg-ref>"
fi

# The minimum macOS: 11 for Apple silicon, 10.13 for Intel
minos="10.13"; [ $have_intel = 1 ] || minos="11.0"

cat > "$RES/welcome.html" <<EOF
<html><head><meta charset="utf-8"></head><body style="font-family:-apple-system,Helvetica;font-size:13px">
<h2>DUBX $VERSION</h2>
<p>Программа устанавливается в папку «Программы» (/Applications) под именем <b>dubx</b>.</p>
<p>Пакет не подписан сертификатом Apple Developer ID и не прошёл нотаризацию.
Если macOS не даёт открыть пакет или программу: Системные настройки → Конфиденциальность и безопасность →
«Всё равно открыть», или правый клик по файлу → «Открыть».</p>
<p>DUBX основан на WSJT-X и распространяется по лицензии GNU GPL версии 3 (текст на следующей странице).</p>
</body></html>
EOF
cp COPYING "$RES/License.txt"

ARCH_FN='function dubx_is_arm() { try { return system.sysctl("hw.optional.arm64") == 1; } catch (e) { return false; } }'
if [ $have_arm = 1 ] && [ $have_intel = 0 ]; then
  # only Apple silicon is in this package: refuse Intel Macs with a clear message
  CHECK='<installation-check script="dubx_check()"/>'
  CHECK_FN='function dubx_check() { if (!dubx_is_arm()) { my.result.title = "DUBX"; my.result.message = "Этот пакет только для Mac с процессором Apple (M1 и новее)."; my.result.type = "Fatal"; return false; } return true; }'
elif [ $have_arm = 0 ]; then
  CHECK='<installation-check script="dubx_check()"/>'
  CHECK_FN='function dubx_check() { if (dubx_is_arm()) { my.result.title = "DUBX"; my.result.message = "Этот пакет только для Mac с процессором Intel."; my.result.type = "Fatal"; return false; } return true; }'
else
  CHECK=""; CHECK_FN=""
fi

cat > "$WORK/distribution.xml" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
  <title>DUBX $VERSION</title>
  <welcome file="welcome.html" mime-type="text/html"/>
  <license file="License.txt" mime-type="text/plain"/>
  <options customize="never" require-scripts="false" hostArchitectures="$hosts"/>
  <domains enable_localSystem="true" enable_anywhere="false" enable_currentUserHome="false"/>
  <volume-check><allowed-os-versions><os-version min="$minos"/></allowed-os-versions></volume-check>
  $CHECK
  <script><![CDATA[
  $ARCH_FN
  $CHECK_FN
  ]]></script>
  <choices-outline>$lines</choices-outline>$choices
</installer-gui-script>
EOF
cat "$WORK/distribution.xml"

productbuild --distribution "$WORK/distribution.xml" --resources "$RES" \
  --package-path "$COMP" "$OUT"
pkgutil --check-signature "$OUT" || true   # unsigned: expected
ls -la "$OUT"
shasum -a 256 "$OUT"
