# Banc de parité du gainable

Vérifie qu'une nouvelle version du pilotage de la Zone Control se comporte comme celle qui tourne (branche `zone-control`).
Hors du dépôt `home_io_control` : ne fait pas partie de la PR.

Un faux gainable répond trame par trame, comme le vrai dans nos journaux radio. Chaque scénario joue les mêmes événements
et compare ce que Home Assistant affiche (mode, consigne, mesure, action, attente, sélecteur), les écritures reçues par
l'unité et le temps radio à l'enregistrement de la version qui tourne (`reference/*.tsv`). Une valeur peut s'afficher au
plus 3 s plus tard.

```bash
./run.sh current ~/Sites/home_io_control                  # la version qui tourne
./run.sh next ~/Sites/home_io_control-zone                # la nouvelle (branche feat/zone-control-native)
PARITY_DEFECT=deaf ./run.sh current ~/Sites/home_io_control   # défaut volontaire : des tests doivent échouer
```

Défauts : `deaf`, `pause`, `slow`, `whole_degrees`, `wrong_room`. `PARITY_RECORD=1` réécrit la référence : seulement depuis
la version qui tourne. Image Docker `hioc-test`, 2 cœurs au plus.

Non couvert, à vérifier sur la carte : identifiants des entités dans HA et HomeKit, portée radio, action `zone_read`.
