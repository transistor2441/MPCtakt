# MPCtakt : liste de souhaits

Mise à jour le 15/12/2026, après la version 0.24.

Les priorités sont à décider ensemble. Les efforts sont donnés en nombre de versions de travail, comme celles livrées jusqu'ici (une version = une demi-journée à une journée d'échanges et de tests sur la MPC).

| Effort | Taille du travail |
| --- | --- |
| **S** | 1 version |
| **M** | 2 à 3 versions |
| **L** | 4 à 6 versions |
| **XL** | plus de 6 versions |

Rappel des limites de la plateforme, qui pèsent sur plusieurs points :
- **Écran** : pas de vraie liste déroulante dynamique dans les pages des plugins. Le menu natif de la MPC s'ouvre vide pour un plugin. Les listes sont donc faites de lignes de texte que le plugin redessine.
- **Boutons physiques** : Shift et les touches de la MPC ne sont pas transmis aux plugins.
- **Processeur** : la MPC est un ARM, beaucoup plus lent qu'un ordinateur. Aujourd'hui, 64 voix coûtent environ 3,5 % d'un bloc audio sur un ordinateur de bureau ; il faut compter plusieurs fois plus sur la MPC.

---

## 1. Effets à la manière de la Digitakt

### 1.1 Les 3 LFO par instrument (priorité forte)
- **Ce que tu aimes** : les réglages des LFO de la Digitakt.
- **Contenu** :
  - forme : sinus, triangle, carré, dent de scie, exponentielle, aléatoire ;
  - vitesse et multiplicateur, calés sur le tempo de la MPC ou libres ;
  - fondu (fade in / out) et phase de départ ;
  - modes de déclenchement Free, Trig, Hold, One, Half ;
  - destination et profondeur.
- **Destinations possibles** : pitch, start, niveau, pan, cutoff, résonance, envois, réduction, et les autres LFO (vitesse ou profondeur), comme sur les machines Elektron.
- **Faisabilité** : bonne.
  - Le tempo et la position dans la mesure arrivent déjà dans le plugin : la sync fonctionne pour Hold et Trig.
  - Le coût en calcul est faible si les LFO sont calculés par bloc et non à chaque échantillon.
  - Pour l'écran : une page LFO avec les trois LFO de l'instrument courant, comme EDIT, et une petite image de la forme d'onde.
- **Effort** : **M**.

### 1.2 Filtre multimode par instrument (priorité forte)
- **Ce que tu aimes** : les filtres de la Digitakt.
- **Contenu** :
  - passe-bas, passe-haut, passe-bande, coupe-bande et pic, en 12 et 24 dB ;
  - cutoff, résonance ;
  - enveloppe de filtre (ADSR plus profondeur), qui réutilise le moteur d'enveloppe déjà écrit ;
  - suivi de clavier.
- **Faisabilité** : bonne.
  - Filtres numériques classiques (state-variable / ladder) au coût raisonnable sur 16 instruments.
  - Le dessin de la courbe du filtre sur l'écran est possible, avec la même technique que les enveloppes.
- **Effort** : **M**, plus **S** pour une page FILTER avec graphique.

### 1.3 Réduction d'échantillonnage / de bits (SRR, BR)
- **Ce que tu aimes** : la sample reduction de la Digitakt.
- **Contenu** : réduction de fréquence d'échantillonnage et de résolution, par instrument, éventuellement modulables par LFO.
- **Faisabilité** : très facile, coût négligeable.
- **Effort** : **S**.

### 1.4 Delay et reverb en envoi (priorité forte)
- **Ce que tu aimes** : la reverb et le delay de la Digitakt.
- **Contenu** :
  - un delay et une reverb partagés, avec un niveau d'envoi par instrument ;
  - delay : temps calé sur le tempo, retour, ping-pong, largeur, filtre dans la boucle ;
  - reverb : taille, pré-delay, amortissement, filtre de sortie.
- **Faisabilité** : bonne, avec une contrainte de routage.
  - Le retour des effets sort sur la sortie principale du plugin.
  - Un instrument envoyé sur un bus (multi-sortie) peut tout de même alimenter les envois, mais l'effet revient sur la sortie principale, pas sur le bus.
  - La reverb est l'effet le plus coûteux. Il faut une reverb algorithmique (de type FDN), pas une reverb à convolution, et mesurer le coût sur la MPC.
- **Effort** : **M** pour le delay, **M** pour la reverb.

### 1.4 bis EQ par instrument (souhaité à terme)
- **Contenu** : EQ par instrument, par exemple un grave et un aigu en plateau, et un ou deux médiums en cloche, avec gain, fréquence et Q.
- **Faisabilité** : bonne. Ce sont des filtres biquad, peu coûteux même sur 16 instruments. Une page avec la courbe de réponse dessinée est possible, avec la même technique que l'enveloppe.
- **Effort** : **M**.

### 1.5 Chorus et saturation
- **Ce que tu en penses** : tu trouves ceux de la Digitakt moins bons.
- **Proposition** : les traiter après les autres, et mieux que la Digitakt :
  - un chorus/ensemble stéréo plus riche ;
  - une saturation à plusieurs caractères (tape, lampe, wavefolder doux) au lieu d'une seule pseudo-disto.
- **Faisabilité** : bonne. Le coût est modéré : chorus en envoi, saturation par instrument avec suréchantillonnage léger.
- **Effort** : **M**.

### 1.6 Boucles en time-stretch
- **Ce que tu aimes** : faire tourner des boucles en time-stretch.
- **Contenu** :
  - un mode « Loop » par instrument : la boucle suit le tempo de la MPC (BPM d'origine lu dans le nom du fichier ou réglé à la main) ;
  - le pitch reste indépendant ;
  - départ calé sur la mesure.
- **Faisabilité** : possible, mais c'est le point le plus lourd.
  - Une qualité correcte pour la batterie et les boucles s'obtient avec un algorithme de type WSOLA (recollage de grains synchronisés).
  - Une qualité studio, comme dans les logiciels du commerce, est hors de portée ici.
  - Il faut aussi faire la synchro de phase avec le séquenceur : redémarrage au bon endroit après un stop, ou quand le tempo change.
  - Le coût est plus élevé qu'une voix normale : il faudra limiter le nombre de boucles étirées en même temps, par exemple 4.
  - Variante plus simple, en plus ou à la place : découper la boucle en tranches sur les transitoires, et redéclencher chaque tranche au bon moment (façon ReCycle). Ce son est souvent préféré pour la batterie, et l'effort est M.
- **Effort** : **L** pour le time-stretch, **M** pour le découpage en tranches.

---

## 2. Kits et samples

### 2.1 Autres formats que le WAV (fait en 0.24)
- **Formats visés** : AIFF, FLAC, MP3 et OGG.
- **Faisabilité** : bonne. Il existe des décodeurs libres en un seul fichier, au domaine public ou sous licence très permissive : dr_flac, dr_mp3 et stb_vorbis. AIFF demande un petit lecteur à écrire.
- **Effort** : **S**.

### 2.2 Remplacement à chaud (« hot swap ») plus poussé
- **Ce qui marche déjà** : la bascule après lecture complète du fichier, et les notes en cours qui finissent avec l'ancien son.
- **Ce qui reste** :
  - le fondu croisé ;
  - la bascule au prochain coup de pad ;
  - la préparation de plusieurs changements à l'arrêt puis leur application d'un coup, avec retour en arrière (« cold swap ») ;
  - le remplacement global en gardant les instruments verrouillés.
- **Remarque** : priorité faible d'après ton retour, puisque le changement de kit entier par Bank/Program te convient très bien.
- **Effort** : **M**.

### 2.3 Recherche de samples similaires
- **Contenu** :
  - une analyse de chaque fichier en tâche de fond : énergie par bande de fréquence, brillance, attaque, durée, bruit / tonal, hauteur ;
  - un index enregistré sur le disque ;
  - sur chaque pad, des boutons « similaire précédent / suivant », à la manière de XO (XLN Audio), et un verrou pour ne pas changer certains pads.
- **Faisabilité** : possible, avec une qualité plus modeste que XO, Atlas ou Sononym, qui utilisent de l'apprentissage automatique.
  - L'analyse d'une grande bibliothèque prendra du temps sur la MPC (de quelques minutes à quelques dizaines de minutes). Elle se fait une seule fois, puis seulement pour les nouveaux fichiers.
  - L'index peut aussi être calculé sur l'ordinateur et copié sur le disque.
- **Effort** : **L**.

---

## 3. Interface

### 3.1 Refonte du navigateur
Pistes tirées des navigateurs existants :
- **Browser de la MPC** : arborescence, lieux, pré-écoute, chargement sur le pad.
- **XO** : 8 emplacements toujours visibles, avec un bouton de chargement par emplacement, l'historique, les favoris, et la navigation par similarité.
- **Pool de la Digitakt** : les samples du projet défilent sur chaque piste avec un seul bouton.

Je n'ai pas trouvé de navigateur de samples à copier parmi les plugins communautaires de l'Open MPC Catalog. Ils chargent surtout leurs propres sons, ou enregistrent l'audio de la MPC.

Propositions concrètes :
- **Grille des 16 pads** à droite de la liste, avec le nom du sample de chaque pad : toucher une case charge le fichier sélectionné dans ce pad. Plus besoin de Pad Load ni de frapper le pad. On voit le kit en même temps qu'on le construit.
- **Pool du projet** : un onglet ou un mode qui liste seulement les samples déjà utilisés, pour changer vite le sample d'un pad, comme la Digitakt.
- **Saut alphabétique** (bande A–Z) dans les longs dossiers.
- **Lignes moins nombreuses mais plus hautes**, ou deux colonnes, selon ce qui se lit le mieux sur l'écran de la Live III.
- **Historique** des derniers fichiers chargés.

Effort : **M** pour la grille de pads, le pool et l'historique ; **S** par point ensuite.

### 3.2 Revue des onglets et des boutons
Certains boutons des autres onglets ne sont pas les mieux choisis (molette au lieu d'interrupteur, ordre, regroupement par 4 sous les Q-Links). À faire en une passe :
1. dresser la liste de ce qui gêne ;
2. réorganiser ;
3. retirer DIAG quand le suivi des pads sera stabilisé.

Effort : **S** à **M**.

---

## 4. Ordre retenu (15/12/2026)
Les effets sont moins prioritaires : tu utilises ceux de la MPC grâce aux bus de MPCtakt.

**Fait en 0.24 :**
- formats audio supplémentaires ;
- essai du navigateur façon XO (onglet BROWSE 2, BROWSE gardé en secours) ;
- Q-Links affectés sur les onglets qui avaient des cases vides.

**Ensuite :**
1. Retours sur BROWSE 2, pool et historique ; revue des boutons des onglets.
2. Recherche par similarité.
3. Découpage de boucles en tranches, puis time-stretch.
4. EQ, filtre et SRR/BR, puis les 3 LFO.
5. Delay, reverb, chorus et saturation, cold swap.
