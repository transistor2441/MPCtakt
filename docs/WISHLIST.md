# MPCtakt : liste de souhaits

Mise à jour le 17/12/2026, avec la version 0.38.

Efforts : **S** = 1 version, **M** = 2 à 3, **L** = 4 à 6, **XL** = plus de 6.

## Fait

| Version | Ajout |
| --- | --- |
| 0.24 | Formats AIFF, FLAC, MP3, OGG ; grille des 16 pads dans le navigateur |
| 0.25-0.26 | Sous-onglets ; curseur de lecture ; favoris et récents |
| 0.27 | Import des programmes MPC (.xpm) ; Cur Pad ; boutons poussoirs |
| 0.29 | Table de CC Digitakt II (un canal par pad) ; touches PAD / FX / BROWSE / MIX / ROUTE / SETUP |
| 0.30-0.31 | Filtre (classiques + Comb, Vowel, Phaser), EQ 4 bandes, 3 LFO façon Digitakt (Sync, modes, fade, phase, 17 destinations), affichage en direct |
| 0.32 | MIXER ; Drive Pre / Post ; courbes réelles du filtre et de l'EQ ; kits dans le navigateur ; renommage des kits et des banques |
| 0.33 | SRR / BR ; 5 caractères de drive ; delay, reverb et chorus en envoi ; time-stretch (onglet STRETCH) ; boutons avec texte ; MIXER revu |
| 0.34 | Envois vers les returns de la MPC (par bus) ; sorties des effets sur bus ; delay / chorus vers la reverb ; pages DELAY, REVERB, CHORUS avec images ; durée en mesures sur STRETCH |
| 0.38 | Sidechain A/B (CC, duck des pads et des retours) ; anneaux LFO ; Sync triolet ; STRETCH avec onde et règle ; onglet FX avec chaîne des effets ; Q-Links SubTab à partir de 0 |
| 0.37 | SDK 1.2 ; Q-Links SubTab de nouveau à partir de 1 ; tuile Sounds et icône Track Edit ; boutons du MIXER plus grands |
| 0.36 | Effets communs dans les kits (Kit FX) ; LFO vers Dly Time / Dly Fdbk / Rev Size / Cho Depth (FX LFO Pad) ; MIDI Out expérimental (port ALSA) |
| 0.35 | Send 1..4 par pad (sorties dédiées pour les submix / returns de la MPC) ; delay Sync / Free ; règles de temps sous les images ; Drive Pre vraiment différent ; EQ revu |

## En attente de validation sur la MPC
- Q-Links : 0.37 (SubTab à partir de 1) donnait à EDIT les Q-Links de WAVE ; retour à 0 en 0.38, à vérifier dans un projet neuf.
- Liste vide au clic molette sur un paramètre discret : quel paramètre ? (les listes viennent des replacementStrings, présents)
- DELAY : marques des répétitions absentes sur la MPC (présentes en test) : à revoir avec une photo.
- EQ + LFO : gain d'EQ sans effet après avoir mis un LFO sur EQ3 Freq (non reproduit hors MPC ; peut-être un Q-Link mal affecté).
- Craquements à l'ouverture de WAVE / VOL ENV en lecture (file de notifications ajoutée en 0.32).
- Implémentation MIDI des réglages ajoutés en 0.30-0.33 (CC des envois, SRR / BR, time-stretch), une fois validés.

- MIDI Out : la MPC voit-elle le port « MPCtakt Midi Out » ?
- Envois vers la MPC : garder Send 1..4 ou passer à un choix MPCtakt / MPC par effet (en réflexion).

## Reste à faire
1. **Recherche de samples similaires** (L) : voir docs/SIMILARITY.md pour l'étude des méthodes.
2. **Filtre** : enveloppe de filtre et suivi de clavier (S à M).
3. **Navigateur** : pool des samples du projet, historique, saut alphabétique (S à M).
4. **Remplacement à chaud** plus poussé : fondu croisé, préparation de plusieurs changements (M, priorité faible).
5. **Interface** : finition visuelle (cosmétique), retrait de DIAG, revue des pages MIX (LEVEL, PITCH, PAN, GAIN) devenues
   en partie doublons du MIXER.

## Abandonné
- Découpage des boucles en tranches (slicing) : trop compliqué à déclencher avec le modèle « un pad = un son ».
