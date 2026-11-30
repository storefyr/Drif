#!/bin/sh
# ============================================================================
# Drif — on-device røgtest på Jolla Phone 2026.
#
# Henter seneste release-RPM, installerer den, kører drif-gpu-check
# (--selftest: 46 scenarier uden hardware; --info: EGL/GL-strenge; og hvis
# WAYLAND_DISPLAY er sat også Wayland-smoke med 120 frames på wl_shm),
# og udskriver en kopier-venlig PASS/FAIL-rapport.
#
# ÉN kommandolinje i telefonens terminal (pipe-formen virker, fordi scriptet
# re-exec'er sig selv med stdin fra /dev/tty, så devel-su stadig kan spørge
# om kodeord):
#   curl -fsSL https://raw.githubusercontent.com/storefyr/Drif/main/scripts/on-device-check.sh | sh
# Alternativt to trin (samme resultat):
#   curl -fsSL .../scripts/on-device-check.sh -o /tmp/drif-check.sh && sh /tmp/drif-check.sh
#
# Valgfrit argument = ønsket version (f.eks. "0.1.0") eller release-nr (f.eks. "1"):
#   curl -fsSL .../scripts/on-device-check.sh | sh -s -- 0.1.0
# ============================================================================
set -u

REPO="storefyr/Drif"
BRANCH="${DRIF_BRANCH:-main}"
API="https://api.github.com/repos/${REPO}/releases/latest"
PKG="drif"
BIN="/usr/bin/drif-gpu-check"
TMP="${TMPDIR:-/tmp}/${PKG}-latest.aarch64.rpm"
RUN_LOG="/tmp/drif-gpu-check-run.log"
RAPPORT="/tmp/drif-rapport.txt"
SELF_URL="${DRIF_SELF_URL:-https://raw.githubusercontent.com/${REPO}/${BRANCH}/scripts/on-device-check.sh}"

fetch() {
    url="$1"
    out="${2:-}"
    if command -v curl >/dev/null 2>&1; then
        if [ -n "$out" ]; then curl -fsSL "$url" -o "$out"; else curl -fsSL "$url"; fi
    elif command -v wget >/dev/null 2>&1; then
        if [ -n "$out" ]; then wget -qO "$out" "$url"; else wget -qO- "$url"; fi
    else
        echo "Fejl: curl eller wget kræves" >&2
        return 1
    fi
}

# Bootstrap til én-linjes-kørsel (curl ... | sh): hvis stdin ikke er en terminal,
# hent scriptet til en fil og kør det igen med stdin fra /dev/tty, så devel-su
# stadig kan spørge om kodeord på terminalen.
if [ ! -t 0 ] && [ -z "${DRIF_REEXEC:-}" ]; then
    tmp="/tmp/$(basename "$SELF_URL")"
    ok=0
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL "$SELF_URL" -o "$tmp" && ok=1
    fi
    if [ "$ok" -eq 0 ] && command -v wget >/dev/null 2>&1; then
        wget -qO "$tmp" "$SELF_URL" && ok=1
    fi
    if [ "$ok" -eq 1 ] && [ -s "$tmp" ]; then
        DRIF_REEXEC=1
        if sh -c 'exec < /dev/tty' 2>/dev/null; then
            exec sh "$tmp" "$@" < /dev/tty
        else
            exec sh "$tmp" "$@"
        fi
    fi
    echo "Advarsel: kører uden terminal på stdin — devel-su kan muligvis ikke spørge om kodeord." >&2
    echo "Tip: brug to-trins-formen:  curl -fsSL $SELF_URL -o $tmp && sh $tmp" >&2
fi

WANT="${1:-}"
if [ -n "$WANT" ]; then
    WANT=$(printf '%s' "$WANT" | sed -E 's/^v//')
    echo "Ønsker version: ${WANT} (venter indtil den findes; prøver hver 12. sekund)"
fi

echo "[1/4] Henter release-info for ${REPO} ..."
attempt=0
URL=""
while :; do
    attempt=$((attempt + 1))
    URL=""
    if JSON=$(fetch "$API"); then
        if [ -n "$WANT" ]; then
            case "$WANT" in
                *.*) PAT="${PKG}-${WANT}-[0-9]*\.aarch64\.rpm$" ;;
                *)   PAT="[-]${WANT}\.aarch64\.rpm$" ;;
            esac
            URL=$(printf '%s\n' "$JSON" | grep -oE '"browser_download_url": *"[^"]*aarch64\.rpm"' \
                | sed -E 's/^.*"([^"]*)"$/\1/' | grep -E "$PAT" | sort -V | tail -n 1)
        else
            URL=$(printf '%s\n' "$JSON" | grep -oE '"browser_download_url": *"[^"]*aarch64\.rpm"' \
                | sed -E 's/^.*"([^"]*)"$/\1/' | sort -V | tail -n 1)
        fi
    fi
    if [ -n "$URL" ]; then
        break
    fi
    if [ "$attempt" -ge 100 ]; then
        echo "Fejl: fandt ikke ${WANT:+version $WANT }efter 100 forsøg (~20 min)." >&2
        exit 1
    fi
    echo "Ikke klar endnu (forsøg ${attempt}) — prøver igen om 12s ..."
    sleep 12
done
NAME=${URL##*/}
echo "Seneste RPM: ${NAME}"

echo "[2/4] Downloader ${NAME} ..."
if ! fetch "$URL" "$TMP"; then
    echo "Fejl: download fejlede." >&2
    exit 1
fi

echo "[3/4] Installerer/opdaterer ${PKG} ..."
if command -v devel-su >/dev/null 2>&1; then
    rc=1
    attempt=0
    while [ "$attempt" -lt 2 ]; do
        if devel-su pkcon install-local -y --allow-untrusted "$TMP"; then
            rc=0
            break
        fi
        rc=$?
        attempt=$((attempt + 1))
        if [ "$rc" -ne 1 ]; then
            break
        fi
        echo "devel-su fejlede (exit 1) — prøv igen og tast kodeordet." >&2
    done
    case "$rc" in
        0) echo "Installeret/opdateret: $(rpm -q "$PKG")" ;;
        5) echo "Allerede nyeste version — fortsætter." ;;
        *) echo "Advarsel: pkcon exit $rc." >&2 ;;
    esac
else
    echo "Advarsel: devel-su ikke fundet — antager at pakken allerede er installeret." >&2
fi
# Strengt tjek: videre kun hvis installeret version matcher den downloadede RPM
INSTALLED=$(rpm -q "$PKG" 2>/dev/null | sed -E "s/^${PKG}-//; s/\.aarch64\$//" || true)
WANTED_VER=$(printf '%s' "$NAME" | sed -E "s/^${PKG}-//; s/\.aarch64\.rpm\$//")
if [ "$INSTALLED" != "$WANTED_VER" ]; then
    echo "FEJL: installeret version ($INSTALLED) matcher ikke downloadet RPM ($WANTED_VER) — afbryder, så rapporten ikke bliver vildledende. Prøv igen (evt. tjek pkcon/devel-su)." >&2
    exit 1
fi

echo "[4/4] Kører drif-gpu-check (selftest + info + wayland-smoke hvis WAYLAND_DISPLAY) ..."
"$BIN" > "$RUN_LOG" 2>&1
EXIT_KODE=$?

# --- rapport ---
SELFTEST_OK=$(grep -Ec "\[drif-selftest\] OK scenarier=[0-9]+/[0-9]+" "$RUN_LOG" 2>/dev/null || true)
SELFTEST_N=$(grep -Eo "scenarier=[0-9]+/[0-9]+" "$RUN_LOG" 2>/dev/null | tail -n 1 || true)
WAYLAND=$(grep -Eo "\[wayland-smoke\] (PASS|FAIL|SKIP).*" "$RUN_LOG" 2>/dev/null | tail -n 1 || true)
GL_VERSION=$(grep -m1 "EGL version" "$RUN_LOG" 2>/dev/null || true)

P=0; F=0
if [ "$SELFTEST_OK" -ge 1 ] && [ "$EXIT_KODE" -eq 0 ]; then P=$((P+1)); else F=$((F+1)); fi
case "$WAYLAND" in
    *PASS*) P=$((P+1));;
    *SKIP*) : ;;
    *) F=$((F+1));;
esac

{
    echo "=== KOPIÉR FRA HER ==="
    echo "Drif on-device røgtest — $(date 2>/dev/null || echo '?')"
    echo "Pakken: $(rpm -q "$PKG" 2>/dev/null || echo '?')"
    echo "Selftest: $([ "$SELFTEST_OK" -ge 1 ] && echo "PASS ($SELFTEST_N)" || echo "FAIL")"
    echo "Wayland-smoke: ${WAYLAND:-ikke kørt}"
    echo "EGL: ${GL_VERSION:-?}"
    echo "drif-gpu-check exit-kode: $EXIT_KODE"
    echo "Samlet: $([ "$F" -eq 0 ] && echo "PASS ($P punkter)" || echo "FAIL ($F fejlede, $P ok)")"
    echo "Fuld log: $RUN_LOG — rapport: $RAPPORT"
    echo "=== KOPIÉR TIL HER ==="
} | tee "$RAPPORT"

[ "$F" -eq 0 ]
