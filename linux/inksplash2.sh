#!/bin/bash
# Lance Splatoon 2 (Inksplash2, runtime dérivé de totk-recomp) avec la config du HANDOFF.md.
# Saves + log : ~/.local/share/inksplash2  (log : run/splat2.log)
# Options utiles (variables d'env) : INKSPLASH_FULLSCREEN=1, INKSPLASH_MOUSE_SENS=2.0, INKSPLASH_PC_INPUT=0 (désactive le mapping PC)
set -u
here="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
work="$here/work"
state="${INKSPLASH_STATE:-${XDG_DATA_HOME:-$HOME/.local/share}/inksplash2}"
mkdir -p "$state/userdata" "$state/run/build"   # (build/: captures F9 / LARECOMP_SHOT_AT)

# version du jeu : 5.5.2 (mise à jour appliquée) ; INKSPLASH_GAME=1.0 pour l'ancienne extraction du jeu de base
if [ "${INKSPLASH_GAME:-5.5.2}" = 1.0 ]; then gd="$work/data"; gb="$work/build/inksplash2"; else gd="$work/data552"; gb="$work/build552/inksplash2"; fi
export INKSPLASH_IMG="${INKSPLASH_IMG:-$gd/img}"
export INKSPLASH_ROMFS="${INKSPLASH_ROMFS:-$gd/romfs}"
export INKSPLASH_USERDATA="${INKSPLASH_USERDATA:-$state/userdata}"
# langue du jeu : celle du système, ou INKSPLASH_LANG=fr / en-US / en-GB / de / es / it / ja ...
# DLC : un dossier par DLC (nom = title id) avec son romfs extrait ; INKSPLASH_AOC= (vide) pour jouer sans DLC
export INKSPLASH_AOC_DIR="${INKSPLASH_AOC_DIR:-$work/data/aoc}"
export INKSPLASH_LIFT_ALL="${INKSPLASH_LIFT_ALL:-1}"
export INKSPLASH_NVN_INT="${INKSPLASH_NVN_INT:-0=53}"
# rythme d'affichage : 0 = celui du jeu (60 i/s en match, 30 en ville). 60 forçait la ville à 60 -> jeu accéléré x2
export INKSPLASH_FPS="${INKSPLASH_FPS:-0}"
export INKSPLASH_FULLSCREEN="${INKSPLASH_FULLSCREEN:-0}"
# son : les effets Aux (traitement fait par le jeu, ex. réverb) renvoient du silence -> court-circuités ; =interleaved pour tester
export INKSPLASH_AUX="${INKSPLASH_AUX:-bypass}"
# ombres : la carte d'ombres à la taille voulue par le jeu (le x2 de TotK rendait l'ombre noire, ex. l'oeil sous les cheveux)
export INKSPLASH_SHADOW_SCALE="${INKSPLASH_SHADOW_SCALE:-1}"
# shaders compilés avant le dessin au lieu de sauter le dessin : le jeu calcule certaines textures UNE seule fois au
# chargement (table BRDF de l'éclairage ambiant) ; sautées, elles restaient vides -> yeux / zones d'ombre noirs.
# (premier lancement plus saccadé le temps de remplir le cache de shaders ; =0 pour l'ancien comportement)
[ "${LARECOMP_SYNC_SHADERS:-1}" != 0 ] && export LARECOMP_SYNC_SHADERS=1 || unset LARECOMP_SYNC_SHADERS
# manette préférée : celle dont le nom SDL contient ce texte (Bluetooth Xbox = "Xbox One Wireless Controller") ;
# sans elle, la première manette trouvée (une filaire par exemple). INKSPLASH_PAD_NAME= (vide) : pas de préférence
export INKSPLASH_PAD_NAME="${INKSPLASH_PAD_NAME-Wireless}"
# encre : vraies requêtes d'occlusion Vulkan (le jeu compte les pixels peints) ; =fake pour l'ancien comportement
export LARECOMP_OCCLUSION="${LARECOMP_OCCLUSION:-real}"
# encre (expérimental, sans effet constaté) : recopie à chaque rendu des textures que le CPU relit ; =1 pour activer
export LARECOMP_VK_WB_ALWAYS="${LARECOMP_VK_WB_ALWAYS:-0}"
# mémoire vidéo max pour le jeu (le reste va en RAM) : la carte a 8 Go et le bureau en utilise ~2,3 ;
# sans limite le jeu remplit la VRAM et le pilote NVIDIA finit par se bloquer (NV_ERR_NO_MEMORY puis STATE_IN_USE)
# (par défaut : le budget que le système donne au jeu, moins une marge ; LARECOMP_VRAM_CAP_MB=4500 pour l'ancien plafond fixe)
[ -n "${LARECOMP_VRAM_CAP_MB:-}" ] && export LARECOMP_VRAM_CAP_MB
# en ligne (serveur Inksplash2) : INKSPLASH_ONLINE=https://serveur -> connexion Discord (navigateur la 1re fois), jeton,
# horaires BCAT et réglages réseau via inksplash2-login ; INKSPLASH_ONLINE=local -> serveur de test sur ce PC
# compte : $state/online/account.txt ; contenu BCAT (horaires) : $state/online/bcat ; INKSPLASH_RELOGIN=1 pour changer de compte
login="${INKSPLASH_LOGIN_BIN:-$work/server/bin/inksplash2-login}"
case "${INKSPLASH_ONLINE:-}" in
    "") ;;
    local) srv=https://127.0.0.1:8443; insecure=-insecure; export INKSPLASH_NET_LOG="${INKSPLASH_NET_LOG:-1}" ;;
    *) srv="$INKSPLASH_ONLINE"; insecure= ;;
esac
if [ -n "${srv:-}" ]; then
    relogin=; [ "${INKSPLASH_RELOGIN:-0}" != 0 ] && relogin=-relogin
    if "$login" -server "$srv" -state "$state/online" $insecure $relogin; then
        set -a; . "$state/online/online.env"; set +a
    else
        echo "connexion au serveur impossible : le jeu démarre hors ligne"
    fi
fi
if [ -n "${INKSPLASH_SERVER_IP:-}" ]; then
    mkdir -p "$state/online/bcat"
    export INKSPLASH_ACCOUNT_FILE="${INKSPLASH_ACCOUNT_FILE:-$state/online/account.txt}"
    export INKSPLASH_BCAT_DIR="${INKSPLASH_BCAT_DIR:-$state/online/bcat}"
fi
# Festival de test, chez soi seulement : INKSPLASH_FES_TEST=<dossier fesdata fait par server/tools/fest.py>. Le contenu
# BCAT du serveur est copié dans $state/bcat-test avec ce dossier Festival à la place (le téléchargement normal n'est
# pas touché ; sans la variable, tout redevient comme avant).
INKSPLASH_FES_TEST="${INKSPLASH_FES_TEST:-}"; INKSPLASH_FES_TEST="${INKSPLASH_FES_TEST/#\~/$HOME}"   # (fish leaves a "~" after "=" as it is)
if [ -n "${INKSPLASH_FES_TEST:-}" ] && [ ! -f "$INKSPLASH_FES_TEST/Festival.byaml" ]; then
    echo "Festival de test introuvable : $INKSPLASH_FES_TEST (pas de Festival.byaml) : ignoré"
elif [ -n "${INKSPLASH_FES_TEST:-}" ]; then
    t="$state/bcat-test"
    rm -rf "$t" && mkdir -p "$t"
    for d in "${INKSPLASH_BCAT_DIR:-$state/online/bcat}"/*/; do
        [ -d "$d" ] && [ "$(basename "$d")" != fesdata ] && cp -r "$d" "$t/"
    done
    mkdir -p "$t/fesdata" && cp "$INKSPLASH_FES_TEST"/*.byaml "$INKSPLASH_FES_TEST"/*.bfres "$INKSPLASH_FES_TEST"/*.szs "$t/fesdata/" 2>/dev/null
    export INKSPLASH_BCAT_DIR="$t"
    echo "Festival de test : $INKSPLASH_FES_TEST"
fi
# Logo de l'écran titre pendant les festivals spéciaux (le jeu n'a que celui d'Halloween) : une copie de l'écran titre
# par type de festival, faite ici depuis tes fichiers du jeu (tools/patch/title_logo.py, refaite seulement si besoin) ;
# le jeu prend celle du festival en cours. INKSPLASH_TITLELOGO_DIR= (vide) : le logo du jeu partout.
repo="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/Inksplash2"; [ -d "$repo/tools" ] || repo="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.."
if [ -z "${INKSPLASH_TITLELOGO_DIR+x}" ] && [ -f "$repo/tools/patch/title_logo.py" ]; then
    python3 "$repo/tools/patch/title_logo.py" build "$INKSPLASH_ROMFS" "$state/titlelogo" \
        && export INKSPLASH_TITLELOGO_DIR="$state/titlelogo" || echo "logos des festivals spéciaux : non préparés (logo du jeu)"
fi
export LD_LIBRARY_PATH="$work/deps/sdl3-install/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# INKSPLASH_MEMCHECK=1 (diagnostic) : la mémoire libérée est remplie (glibc perturb) : une lecture après libération
# plante plus tôt, plus près du coupable. (glibc.malloc.check=3 / libc_malloc_debug : inutilisable, le pilote NVIDIA libère
# dès son initialisation un pointeur que ce mode refuse)
if [ "${INKSPLASH_MEMCHECK:-0}" != 0 ]; then
    export GLIBC_TUNABLES="glibc.malloc.perturb=165${GLIBC_TUNABLES:+:$GLIBC_TUNABLES}"
    echo "vérification mémoire activée (INKSPLASH_MEMCHECK)"
fi

cd "$state/run"
# Logs précédents gardés, horodatés (run/logs/splat2-AAAAMMJJ-HHMMSS.log) : les 10 derniers, aucun de plus de 200 Mo
# (un lancement avec INKSPLASH_NET_LOG=1 a écrit 80 Go en moins de 10 min, puis sa copie ici).
mkdir -p logs
if [ -f splat2.log ]; then
    [ "$(stat -c %s splat2.log)" -le $((200 << 20)) ] && cp -f splat2.log "logs/splat2-$(date -r splat2.log +%Y%m%d-%H%M%S).log"
    mv -f splat2.log splat2.prev.log
fi
find logs -name 'splat2-*.log' -size +200M -delete 2>/dev/null
ls -1t logs/splat2-*.log 2>/dev/null | tail -n +11 | xargs -r rm -f --
rm -f splat2.more.log splat2.more.prev.log
echo "log : $state/run/splat2.log"
# Icône et nom dans la barre des tâches : branding/app-icon.png du dépôt (si présent) installé avec une entrée de bureau ;
# la fenêtre du jeu a l'app id "inksplash2", que les barres des tâches / docks associent à cette entrée.
icon_src="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/Inksplash2/branding/app-icon.png"
[ -f "$icon_src" ] || icon_src="$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../branding/app-icon.png"
if [ -f "$icon_src" ]; then
    icon_dir="${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/256x256/apps"
    app_dir="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
    mkdir -p "$icon_dir" "$app_dir"
    if ! cmp -s "$icon_src" "$icon_dir/inksplash2.png"; then
        cp -f "$icon_src" "$icon_dir/inksplash2.png"
        command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q "${icon_dir%/256x256/apps}" 2>/dev/null
    fi
    desk="$app_dir/inksplash2.desktop"
    want="[Desktop Entry]
Type=Application
Name=Inksplash2
Comment=Splatoon 2 (Inksplash2)
Exec=$(readlink -f "${BASH_SOURCE[0]}")
Icon=inksplash2
StartupWMClass=inksplash2
Categories=Game;
Terminal=false"
    [ "$(cat "$desk" 2>/dev/null)" = "$want" ] || printf '%s\n' "$want" > "$desk"
fi

# Taille du log plafonnée (INKSPLASH_LOG_CAP_MB, 512 par défaut, 0 = sans limite) : au-delà, la suite va dans
# splat2.more.log, qui repart à zéro à chaque moitié du plafond (le précédent gardé en splat2.more.prev.log).
cap=$(( ${INKSPLASH_LOG_CAP_MB:-512} * 1048576 ))
"${INKSPLASH_BIN:-$gb}" "$@" 2>&1 | awk -v cap="$cap" '
    BEGIN { f = "splat2.log"; lim = cap }
    { print; print > f; n += length($0) + 1
      if (cap && n >= lim) {
          close(f)
          if (f != "splat2.log") system("mv -f splat2.more.log splat2.more.prev.log")
          else print "[log] log over " int(cap / 1048576) " MB: continued in splat2.more.log (INKSPLASH_LOG_CAP_MB)" >> f
          close(f); f = "splat2.more.log"; lim = cap / 2; n = 0
      } }'
code=${PIPESTATUS[0]}
# Résumé court du log (quelques dizaines de Ko, tools/logsum.py) : c'est lui qu'il faut envoyer en cas de problème
for ls in "$here/Inksplash2/tools/logsum.py" "$here/tools/logsum.py" "$here/../tools/logsum.py"; do
    if [ -f "$ls" ] && command -v python3 >/dev/null; then
        python3 -I "$ls" splat2.log splat2.more.prev.log splat2.more.log -o splat2.short.log &&
            echo "résumé du log : $state/run/splat2.short.log"
        break
    fi
done
# rapport de crash : proposé après une erreur (terminal interactif seulement, en ligne), envoie le résumé et le log
# (sa fin, 8 Mo au plus) au serveur
# (un crash se voit aussi dans le log, même si le code de sortie est 0)
crashed=$code; [ "$code" = 0 ] && grep -qs '^\[crash\] ' splat2.log splat2.more.log && crashed=crash
if [ "$crashed" != 0 ] && [ -n "${srv:-}" ] && [ -t 0 ] && [ -s "$state/online/credential" ]; then
    echo "le jeu s'est arrêté avec une erreur (code $crashed)"
    read -r -p "Envoyer le rapport de crash au serveur Inksplash2 ? [o/N] " rep
    case "$rep" in
        [oOyY]*) "$login" -server "$srv" -state "$state/online" $insecure -report splat2.short.log -report splat2.log &&
            echo "rapport envoyé, merci !" ;;
    esac
fi
exit "$code"
