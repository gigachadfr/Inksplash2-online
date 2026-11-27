# Splatoon 2 sur PC (Windows) — Inksplash2-online

Le jeu est **recompilé sur ton PC à partir de TA copie** de Splatoon 2 : aucun fichier du jeu n'est fourni ici, et le
dossier `Splatoon2` que l'installateur crée est pour toi seul (ne le partage pas).

## Ce qu'il te faut

- Windows 10 ou 11, 64 bits, une carte graphique compatible **Vulkan** (pilotes à jour : NVIDIA, AMD, Intel Arc).
- 16 Go de RAM conseillés (12 minimum), environ **25 Go libres**, un processeur avec AVX2 (tous les Ryzen, Intel depuis
  2013 ; sinon une version plus lente est compilée).
- Depuis **ta Switch** : `prod.keys` et les fichiers `.nsp` de Splatoon 2 — le jeu, **la mise à jour 5.5.2**, et les DLC
  si tu les as (Octo Expansion…).

## Installation

1. Télécharge ce dépôt (bouton vert **Code → Download ZIP**) et décompresse-le dans un dossier **sans espaces ni accents**
   dans le chemin, par exemple `C:\Inksplash2`.
2. Mets `prod.keys` et tes `.nsp` dans le dossier `windows\jeu` (crée-le s'il n'existe pas).
3. Double-clique sur `windows\setup.bat`. Il télécharge les outils, extrait le jeu, le recompile et le compile :
   compte **de 15 minutes à 1 heure** selon le PC. Si ça s'arrête sur une erreur, relance-le : il reprend où il en était.
   En cas de souci, envoie `windows\cache\setup.log` (et le dernier journal de `windows\cache`).
4. Lance le jeu avec `windows\Splatoon2\Jouer.bat`.

## Mettre à jour

Double-clique sur `windows\update.bat` : il télécharge la dernière version depuis GitHub, remplace les fichiers du
projet (sans toucher à `windows\jeu`, `work`, `cache` ni `Splatoon2`) puis relance `setup.bat`, qui ne recompile que
ce qui a changé. Pas besoin de retélécharger le ZIP.

## En ligne

La première fois, `Jouer.bat` ouvre ton navigateur pour te connecter avec **Discord** (ton pseudo Discord devient ton nom
en jeu, 10 caractères max). Ensuite c'est automatique. Les parties sont en **pair-à-pair**, comme sur Switch : le serveur
ne fait que la connexion et le matchmaking.

Pour jouer hors ligne : lance `Jouer.bat` avec la variable `SERVEUR` vide (`set SERVEUR=` dans une invite de commandes,
puis `Jouer.bat`).

Sauvegardes et journaux : `%APPDATA%\Inksplash2`.
