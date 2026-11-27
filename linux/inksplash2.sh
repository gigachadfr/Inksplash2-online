#!/bin/bash
# Lance Splatoon 2 (Inksplash2 / runtime totk-recomp) avec la config du HANDOFF.md.
# Saves + log : ~/.local/share/inksplash2  (log : run/splat2.log)
# Options utiles (variables d'env) : TOTK_FULLSCREEN=1, TOTK_MOUSE_SENS=2.0, TOTK_PC_INPUT=0 (désactive le mapping PC)
set -u
here="$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")" && pwd)"
work="$here/work"
state="${TOTK_STATE:-${XDG_DATA_HOME:-$HOME/.local/share}/inksplash2}"
mkdir -p "$state/userdata" "$state/run/build"   # (build/: captures F9 / LARECOMP_SHOT_AT)

# version du jeu : 5.5.2 (mise à jour appliquée) ; TOTK_GAME=1.0 pour l'ancienne extraction du jeu de base
if [ "${TOTK_GAME:-5.5.2}" = 1.0 ]; then gd="$work/data"; gb="$work/build/totk"; else gd="$work/data552"; gb="$work/build552/totk"; fi
export TOTK_IMG="${TOTK_IMG:-$gd/img}"
export TOTK_ROMFS="${TOTK_ROMFS:-$gd/romfs}"
export TOTK_USERDATA="${TOTK_USERDATA:-$state/userdata}"
# langue du jeu : celle du système, ou TOTK_LANG=fr / en-US / en-GB / de / es / it / ja ...
# DLC : un dossier par DLC (nom = title id) avec son romfs extrait ; TOTK_AOC= (vide) pour jouer sans DLC
export TOTK_AOC_DIR="${TOTK_AOC_DIR:-$work/data/aoc}"
export TOTK_LIFT_ALL="${TOTK_LIFT_ALL:-1}"
export TOTK_NVN_INT="${TOTK_NVN_INT:-0=53}"
# rythme d'affichage : 0 = celui du jeu (60 i/s en match, 30 en ville). 60 forçait la ville à 60 -> jeu accéléré x2
export TOTK_FPS="${TOTK_FPS:-0}"
export TOTK_FULLSCREEN="${TOTK_FULLSCREEN:-0}"
# son : les effets Aux (traitement fait par le jeu, ex. réverb) renvoient du silence -> court-circuités ; =interleaved pour tester
export TOTK_AUX="${TOTK_AUX:-bypass}"
# ombres : la carte d'ombres à la taille voulue par le jeu (le x2 de TotK rendait l'ombre noire, ex. l'oeil sous les cheveux)
export TOTK_SHADOW_SCALE="${TOTK_SHADOW_SCALE:-1}"
# shaders compilés avant le dessin au lieu de sauter le dessin : le jeu calcule certaines textures UNE seule fois au
# chargement (table BRDF de l'éclairage ambiant) ; sautées, elles restaient vides -> yeux / zones d'ombre noirs.
# (premier lancement plus saccadé le temps de remplir le cache de shaders ; =0 pour l'ancien comportement)
[ "${LARECOMP_SYNC_SHADERS:-1}" != 0 ] && export LARECOMP_SYNC_SHADERS=1 || unset LARECOMP_SYNC_SHADERS
# manette utilisée : celle dont le nom SDL contient ce texte (Bluetooth Xbox = "Xbox One Wireless Controller").
# TOTK_PAD_NAME= (vide) pour reprendre la première manette trouvée
export TOTK_PAD_NAME="${TOTK_PAD_NAME-Wireless}"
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
export LD_LIBRARY_PATH="$work/deps/sdl3-install/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

cd "$state/run"
mkdir -p logs   # (chaque log précédent est gardé, horodaté : run/logs/splat2-AAAAMMJJ-HHMMSS.log)
[ -f splat2.log ] && cp -f splat2.log "logs/splat2-$(date -r splat2.log +%Y%m%d-%H%M%S).log" && mv -f splat2.log splat2.prev.log
echo "log : $state/run/splat2.log"
exec "${TOTK_BIN:-$gb}" "$@" 2>&1 | tee splat2.log
