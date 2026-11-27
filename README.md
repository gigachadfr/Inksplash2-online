# Inksplash2-online

**Splatoon 2 sur PC (Windows et Linux), recompilé à partir de ta propre copie du jeu, avec le jeu en ligne sur notre
propre serveur.**

Le code du jeu (le module `main` de Splatoon 2, version **5.5.2**) est traduit de l'ARM de la Switch vers du C, puis
compilé pour ton processeur (Intel ou AMD). Il n'y a pas d'émulateur : le jeu tourne nativement. Les parties du
système de la Switch sont réécrites en C++ (réseau, comptes, sauvegardes, son…), et le rendu passe par Vulkan.

> **Aucun fichier du jeu, aucune clé ni aucun code du jeu dans ce dépôt.** Il te faut ton propre Splatoon 2 dumpé
> depuis ta Switch (`prod.keys` + les `.nsp`). L'installateur fabrique le jeu chez toi, à partir de tes fichiers.

## 🎮 Jouer

- **Windows 10/11 :** suis le guide [`windows/LISEZMOI.md`](windows/LISEZMOI.md). En résumé : tes `.nsp` et
  `prod.keys` dans `windows\jeu`, double-clic sur `windows\setup.bat`, puis `Jouer.bat`. Pour mettre à jour : `windows\update.bat`.
- **Linux :** lanceur [`linux/inksplash2.sh`](linux/inksplash2.sh) (compilation : voir
  [`notes/HANDOFF.md`](notes/HANDOFF.md) et [`notes/INK_NOTES.md`](notes/INK_NOTES.md)).

Il faut une carte graphique compatible **Vulkan**, environ 25 Go libres pour l'installation et 16 Go de RAM conseillés.

## ✅ Ce qui marche

**Solo**
- Le jeu complet en **5.5.2**, avec le **DLC Octo Expansion** si tu l'as.
- Création du personnage, **tutoriel terminé**, **Chromapolis** (la ville), **mode Héros** (histoire).
- **Encre et peinture**, **nage en calamar**, escalade des murs, tirs et armes.
- **Son**, **ombres**, **éclairage** (lumière ambiante, lumières des réservoirs d'encre).
- **Manette** (visée gyroscopique simulée avec le stick, manettes Bluetooth), clavier et souris ;
  60 i/s en combat, 30 en ville comme sur Switch.

**En ligne** (serveur Inksplash2, dossier [`server/`](server/))
- **Connexion avec Discord** : ton pseudo Discord devient ton nom en jeu.
- Connexion au serveur, **hall**, **recherche de partie** et **matchmaking** (Guerre de territoire) : on arrive jusqu'à
  « En attente de joueurs… » avec les stages du moment.
- Horaires des stages / modes et contenu des festivals (BCAT) envoyés par le serveur.
- Les parties se jouent en **pair-à-pair** comme sur Switch : le serveur ne fait que la connexion et le matchmaking.

## 🚧 En cours / pas encore testé

- **Première vraie partie à plusieurs** : c'est le test en cours avec les premiers joueurs Windows.
- Joueurs derrière un **CGNAT** (Starlink, certaines box 4G/5G) : il manque encore un relais. Ils arrivent au hall,
  mais les parties avec eux peuvent échouer.
- Salons privés et Salmon Run en ligne : pas encore testés. Liste d'amis, classements et rediffusions (stockage des
  données) : pas encore faits.
- Problèmes connus : un visage manque parfois, les méduses de la ville sont étirées, une partie de l'effet audio
  (réverbération) est désactivée, et le texte de version de l'écran titre s'affiche mal sous Windows.

## 🖥️ Le serveur

Le serveur est écrit en Go ([`server/`](server/)). Il fait :
- la connexion Discord (OAuth) et les jetons des joueurs ;
- le protocole en ligne du jeu (NEX par WebSocket : authentification, matchmaking, NAT traversal) ;
- le test de NAT ;
- la distribution du contenu BCAT.

Il est actuellement hébergé temporairement derrière un tunnel Cloudflare, en attendant une instance Oracle Cloud.
Installation et variantes : [`server/DEPLOY.md`](server/DEPLOY.md).

## 🔧 Comment c'est fait (pour les curieux)

| Dossier | Contenu |
|---|---|
| `baseline/totk-recomp/` | Runtime et recompilateur (`tools/recomp/gen.py` : AArch64 → C), HLE des services Switch (`runtime/hle_*.cpp` : réseau, TLS, comptes, BCAT, son, manettes…), rendu NVN → Vulkan |
| `windows/` | Installateur Windows (`setup.bat` / `setup.py`) et guide des joueurs |
| `linux/` | Lanceur Linux |
| `server/` | Serveur en ligne (Go) et outil de connexion `inksplash2-login` |
| `tools/extract/` | Extraction des `.nsp` (ExeFS, RomFS, mise à jour, DLC) avec LibHac |
| `tools/windows/` | Construction des bibliothèques Windows (SDL3, Opus, libvpx, OpenSSL) |
| `notes/` | Notes de recherche et de débogage (encre, éclairage, réseau, portage Windows…) |
| `net/` | Recherche sur le réseau de Splatoon 2 (Pia, NEX) |

## Crédits et licence

- **[totk-recomp](https://github.com/Muhammad1259-sigma/totk-recomp)** par les contributeurs de totk-recomp (MIT) :
  le runtime de recompilation statique (portage Linux / Steam Deck de *Tears of the Kingdom*) sur lequel ce projet
  repose, sous `baseline/totk-recomp/`, avec sa propre `LICENSE` et ses notices tierces.
- **[Inksplash2](https://github.com/azlekayn/Inksplash2)** par azlekayn : le portage de Splatoon 2 sur ce runtime,
  dont ce dépôt est un fork.
- **[sp2decomp](https://github.com/bangmcpe3321/sp2decomp)** par bangmcpe3321 (MIT) : les notes de rétro-ingénierie de
  Splatoon 2 et les outils NSO (`tools/nso`, `tools/static`).
- **[LibHac](https://github.com/Thealexbarney/LibHac)** (MIT) : lecture des `.nsp` dans l'outil d'extraction
  (`tools/extract/LICENSE-LibHac.txt`).

Ce projet est sous licence MIT (voir [`LICENSE`](LICENSE)).
Splatoon est une marque de Nintendo. Ce projet n'est ni affilié à Nintendo, ni approuvé par Nintendo.
