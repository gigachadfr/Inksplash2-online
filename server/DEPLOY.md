# Déployer le serveur Inksplash2-online (Oracle Cloud, offre gratuite)

Le serveur fait l'authentification, le matchmaking NEX, la connexion Discord, la distribution des horaires (BCAT) et le
test de NAT. Les parties elles-mêmes sont en pair-à-pair entre joueurs.

## 1. Instances (console Oracle)

- **Instance principale** : Ubuntu 24.04, forme **Ampere A1** (ARM, gratuite : 1 OCPU / 6 Go suffisent) → binaire
  `inksplash2-server-arm64`. (Une **VM.Standard.E2.1.Micro** AMD gratuite marche aussi → `inksplash2-server-amd64`.)
- **Deuxième instance (petite)** pour le test de NAT : la console compare ce que voient deux adresses IP différentes.
  Une E2.1.Micro gratuite suffit ; elle ne fait tourner que `inksplash2-nat.service`. Sans elle ça marche quand même,
  mais la détection du type de NAT est moins précise.
- Note les **IP publiques** des deux instances.

## 2. Ports à ouvrir

Dans le **VCN → Security List** (règles d'entrée, source 0.0.0.0/0) :

| Instance | Protocole | Ports |
|---|---|---|
| principale | TCP | 443 |
| principale | UDP | 10025, 10125, 33334, 33335 |
| NAT (2e) | UDP | 10025, 10125, 33334, 33335 |

Les images Ubuntu d'Oracle ont aussi un pare-feu **iptables** dans l'instance :

```sh
sudo iptables -I INPUT -p tcp --dport 443 -j ACCEPT          # (instance principale)
for p in 10025 10125 33334 33335; do sudo iptables -I INPUT -p udp --dport $p -j ACCEPT; done
sudo netfilter-persistent save
```

## 3. DNS (Cloudflare)

Enregistrement **A** `splat` → IP publique de l'instance principale, **proxy désactivé (nuage gris, « DNS only »)** :
le jeu parle au serveur en TLS avec des noms d'hôte Nintendo et en UDP, ce que le proxy Cloudflare ne transmet pas.

## 4. Discord

https://discord.com/developers/applications → l'application → **OAuth2** → *Redirects* :
`https://splat.giga-chad.eu/auth/discord/callback`. Copie le **Client Secret** dans le fichier d'environnement (étape 5),
nulle part ailleurs.

## 5. Installation (instance principale)

```sh
sudo useradd --system --home /var/lib/inksplash2 --shell /usr/sbin/nologin inksplash2
sudo mkdir -p /opt/inksplash2 /var/lib/inksplash2/bcat /etc/inksplash2
sudo cp inksplash2-server-arm64 /opt/inksplash2/inksplash2-server
sudo cp deploy/inksplash2.env.example /etc/inksplash2/inksplash2.env   # puis édite : secret Discord, IP publiques
sudo chmod 600 /etc/inksplash2/inksplash2.env
sudo cp -r <horaires>/vsdata <horaires>/coopdata <horaires>/fesdata /var/lib/inksplash2/bcat/
sudo chown -R inksplash2: /var/lib/inksplash2
sudo cp deploy/inksplash2.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now inksplash2
journalctl -u inksplash2 -f
```

Le certificat HTTPS (Let's Encrypt) est obtenu tout seul à la première connexion sur https://splat.giga-chad.eu.

Deuxième instance : même utilisateur et binaire, puis `deploy/inksplash2-nat.service`.

## 6. Mise à jour

Copier le nouveau binaire dans `/opt/inksplash2/` puis `sudo systemctl restart inksplash2`. Les comptes et la clé
secrète sont dans `/var/lib/inksplash2` (à sauvegarder).

## 7. Variante : machine perso derrière un tunnel Cloudflare (temporaire)

Sans port ouvert ni UDP (box Starlink, CGNAT) : le serveur écoute en HTTP sur 127.0.0.1 et le tunnel Cloudflare
lui amène le HTTPS de `splat.giga-chad.eu` (WebSocket compris).

- `inksplash2-server -behind-proxy` : adresse du joueur lue dans `CF-Connecting-IP`, pas de test NAT UDP ;
  `/api/config` répond `"proxy": true` et l'IP vue du joueur.
- `inksplash2-login` écrit alors `INKSPLASH_SERVER_HOST`, `INKSPLASH_NATCHECK=local` et `INKSPLASH_PUBLIC_IP` :
  le jeu passe par ce nom de domaine (certificat vérifié normalement) et répond lui-même au test NAT.
- `-public-addr` : un nom Nintendo (redirigé par le jeu vers le serveur), pas `127.0.0.1`.
- Tunnel (config locale `~/.cloudflared/config.yml`), avant la règle `http_status:404` :

      - hostname: splat.giga-chad.eu
        service: http://127.0.0.1:8650

  puis `cloudflared tunnel route dns <tunnel> splat.giga-chad.eu` et redémarrer cloudflared.
- Service : `deploy/inksplash2-tunnel.service` (service utilisateur, voir l'en-tête).

Pour revenir sur Oracle : supprimer l'enregistrement CNAME `splat` (tunnel) et remettre l'enregistrement A en DNS only.

## 8. Replays des matchs (cartes des stages)

Chaque jeu envoie son enregistrement après un match en ligne (gardés dans `<data>/replays/`, les 5000 derniers) ; la page
est `/replay/<id>`, avec un lien dans l'historique des combats du profil. Sans carte, les trajets s'affichent sur un quadrillage.
L'encre au sol a besoin d'une carte et d'une version du jeu qui l'envoie (`runtime/hle_inkrec.cpp`).

Salmon Run : le jeu d'un des participants enregistre le service (`runtime/hle_cooprec.cpp`) et l'envoie avec son encre ;
gardés dans `<data>/replays/coop/`, les 1500 derniers. Leurs cartes (`Shake*`) viennent des collisions des stages.

Les cartes sont dessinées depuis les fichiers du jeu et ne vont jamais dans git :

    go build -o inksplash2-stagemaps ./cmd/inksplash2-stagemaps
    ./inksplash2-stagemaps -out stage-maps <romfs du jeu de base> <romfs de la mise à jour>

puis copier `stage-maps/` dans `<data>/` (environ 5 Mo, aucun redémarrage nécessaire).

## 9. Festivals (éditeur du site)

`https://splat.giga-chad.eu/admin/festivals`, réservé aux comptes Discord listés dans `INKSPLASH_ADMINS` (ids
Discord séparés par des virgules, dans le fichier d'environnement). Les autres comptes reçoivent une page introuvable.

- Chaque festival est un dossier `<data>/festivals/<nom>/` : `fest.json` (dates, équipes, couleurs, dialogues Perle /
  Marina en FR et EN, décor du Square), les deux images d'équipe et `fesdata/`, le dossier BCAT généré.
- « Générer » lance `python3 -I tools/fest.py build …`, avec Python 3 et Pillow sur le serveur.
  - fest.py : `INKSPLASH_FEST_TOOL`, par défaut `<binaire>/../tools/fest.py`.
  - Le festival de base de Nintendo vient de `$INKSPLASH_BCAT_DIR/fesdata`. Il n'est jamais modifié.
- Servi aux joueurs : le festival **publié** et **généré** dont l'annonce est passée, le plus récent si plusieurs.
  Sans festival de ce genre, c'est `$INKSPLASH_BCAT_DIR/fesdata`. Le lanceur télécharge les fichiers au démarrage du
  jeu, et le jeu enchaîne seul annonce, festival et résultats d'après les dates.
- Dialogues :
  - ResultA est montré quand la **2e** équipe gagne, ResultB quand la 1re gagne. La page les présente ainsi.
  - Le jeu ne remontre pas les dialogues d'un numéro de festival qu'il a déjà affiché : chaque nouveau festival reçoit
    un numéro neuf.
- Textes : une version par langue du jeu (fr, en, de, es, it, nl, ru, ja). Le français et l'anglais sont obligatoires,
  et une langue absente prend l'anglais. Chaque langue s'importe et s'exporte en `.txt` (`fr.txt`, `de.txt`…) ; le
  format est décrit en tête de `cmd/inksplash2-server/festtext.go`. Les titres des joueurs viennent du jeu : il ajoute
  son propre mot de rang au *nom court* de l'équipe.
- `inksplash2-server fest-build -data DIR -bcat DIR NOM` fait la même chose que le bouton « Générer », depuis ssh.
- Le bot crée un **événement Discord** une semaine avant le début de chaque festival publié et généré. Il le démarre au
  début du festival et le termine à la fin. Il lui faut la permission « Créer des événements » ; le journal du bot dit
  au démarrage si elle manque. À l'annonce, quand le vote ouvre, son message « Splatfest announced » mentionne le rôle
  `BOT_FEST_ROLE`.

## 10. Chat du jeu

Un chat texte avec GIF, à droite de l'image du jeu (`runtime/hle_chat.cpp`, serveur : `cmd/inksplash2-server/chat.go`, adresse
`/api/chat`, en WebSocket). Hors match, tout le monde se parle ; pendant un match, seulement ses joueurs, des deux équipes.

- `INKSPLASH_KLIPY_KEY` (fichier d'environnement, jamais dans git) : la clé d'application KLIPY, créée sur
  `partner.klipy.com`. Sans elle le chat marche, sans la recherche de GIF. La clé de test est limitée à 100 demandes par
  heure pour tout le monde : demander la clé de production sur le même site.
- Les jeux demandent et affichent les GIF directement chez KLIPY (c'est dans ses conditions) : rien ne passe par le serveur.
- Liens collés par les joueurs : KLIPY, Tenor, Giphy et les pièces jointes `.gif` de Discord. Celles de Discord ne s'ouvrent
  qu'avec une signature valable un jour : le serveur la demande à Discord avec le bot (`DISCORD_BOT_TOKEN`, déjà utilisé pour
  les photos de profil ; `chatsign.go`), les jeux chargent ensuite l'image chez Discord. Sans le bot, ces GIF affichent une croix.
- `INKSPLASH_ADMINS` : ces comptes peuvent supprimer un message ou rendre un joueur muet une heure, depuis le chat.
- Les messages ne sont jamais écrits sur le disque ni dans le journal : les 100 derniers sont en mémoire. `<data>/chat.json`
  garde les GIF favoris, les joueurs masqués et les comptes muets.
- Le journal dit quand un jeu annonce un match que le serveur ne reconnaît pas (`says a battle is on`), avec le mode de
  la session : c'est ainsi que se règle `inMatches`.

## 11. Sauvegardes modifiées
Au démarrage du jeu et à chaque sauvegarde envoyée par le launcher, le serveur compare `save.dat` à ce que le compte avait avant (`saveguard.go`). Une sauvegarde
connue passe tout de suite. Une inconnue (hors ligne, copie de secours) passe aussi, sauf si elle contient ce que personne n'a pu gagner entre-temps : seules ces
parties reviennent en arrière. Le journal du serveur l'écrit (`[guard]`), et la version d'origine reste chez le joueur (`userdata/save-before-fix/`).

- Il faut `data/savekey.bin` (256 octets, la table de clés du format de sauvegarde). Elle n'est pas dans le dépôt. Sans elle, rien n'est comparé ni changé.
- `data/saveguard/<pid>.json` : empreintes connues et résumé de la sauvegarde. Supprimer ce fichier fait repartir le compte de zéro.
- `data/saves-edited/<pid>/` : versions en ligne écartées.
- Une seule fois, serveur arrêté, après une copie de `data/saves` : `inksplash2-server saveguard -data data` (montre seulement), puis avec `-apply`.
