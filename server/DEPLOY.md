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
