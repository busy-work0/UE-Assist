# UE Assist

**[Français](#français) · [English](#english)**

Plugin **Editor** pour Unreal Engine 5.8 : un assistant IA qui pilote l'éditeur depuis un seul panneau. Chat avec mémoire et pièces jointes, modèle **local** par défaut (texte, code, vision, images), fournisseurs **en ligne** en option.

An **Editor** plugin for Unreal Engine 5.8: an AI assistant that drives the editor from a single panel. Chat with memory and attachments, **local** models by default (text, code, vision, images), optional **online** providers.

> Pré-alpha / pre-alpha (0.9.0) · Windows x64 · Unreal Engine 5.8 · [MIT](LICENSE)

---

## Français

### Nouveautés de la 0.9 (en bref)

- **L'agent s'adapte à ton modèle** : avec un petit modèle local, il ne voit que les outils utiles à ta demande, pour moins se tromper d'outil. Rien à régler.
- **Chaque modification est relue** : le résultat de chaque outil d'écriture se termine par `Vérifié`, `Écart` ou `Non vérifiable`. Un écart n'annule rien : Ctrl+Z fonctionne toujours.
- **Le plugin apprend ton modèle** : chaque tâche agent met à jour sa fiabilité mesurée, tout seul.
- **Réponses plus rapides (décodage spéculatif)**, seulement si ton modèle tient **entièrement** dans la mémoire de la carte graphique, sans la vision, et qu'un petit modèle de la même famille est dans le même dossier (ex. Qwen2.5-0.5B à côté de Qwen2.5-14B). Le texte produit reste exactement le même. Sinon rien ne change. Désactivable : *Local > Avancé*.

Détails : [Mode agent](#mode-agent) et [Mémoire : GPU, RAM et disque](#mémoire--gpu-ram-et-disque).

### Ce que fait le plugin

- **Chat avec mémoire** : en `Texte / Code`, la conversation continue d'un message à l'autre (le modèle se souvient des échanges précédents). Bouton `Nouvelle conversation` pour repartir de zéro ; l'Historique rouvre une ancienne conversation.
- **Pièces jointes** : images, PDF, documents texte et fichiers de code, envoyés comme références avec le message (et avec les plans, scripts et code).
- **Mode agent** : en `Agent (outils)`, le modèle lit le niveau, les acteurs, les assets et les fichiers du projet, puis agit lui-même avec les outils de l'éditeur (propriétés comme dans le panneau Details, transformations, outils de niveau, Python, console), étape par étape. Chaque écriture suit les règles du projet.
- **Local par défaut** : modèles GGUF servis par `llama-server` (llama.cpp), réglés automatiquement selon le PC. Les modèles **vision** lisent les images jointes (projecteur `mmproj` chargé tout seul). Aucune requête ne quitte la machine tant que le projet ne l'autorise pas.
- **Images générées en local** avec stable-diffusion.cpp (Stable Diffusion 1.x/2.x, SDXL, SD-Turbo, SD3.5, Flux, Qwen-Image, Z-Image...), importées en textures.
- **En ligne si tu le choisis** : Anthropic (Claude), tout fournisseur compatible OpenAI, et des services d'image, de vidéo ou de 3D décrits en JSON (exemples fournis : Seedance, Meshy).
- **Rien n'est appliqué sans toi** : plans d'actions Unreal, scripts Python et code C++ sont d'abord affichés (diff pour le code), puis appliqués par `APPLIQUER`, dans une transaction annulable (Ctrl+Z) ou avec une copie de sauvegarde.
- **Corrections automatiques bornées**, puis escalade en ligne automatique (option) si le modèle local n'y arrive pas.
- **File de tâches persistante** avec `PAUSE` / `REPRENDRE` et `ANNULER`, mémoire du projet, scores de réussite mesurés.
- **Agents externes** : les outils du plugin sont publiés dans le Toolset Registry d'UE 5.8 (serveur Unreal MCP, AI Assistant d'Epic), avec les mêmes validations.

### Prérequis

- Windows 10/11 x64, Unreal Engine **5.8** (projet Blueprint ou C++).
- Pour compiler depuis les sources seulement : un projet **C++** et Visual Studio 2022 avec les outils C++ pour Unreal.
- Un modèle GGUF (voir [Modèles compatibles](#modèles-compatibles)). Aucun modèle n'est fourni.
- GPU conseillé : NVIDIA (CUDA), ou toute carte compatible Vulkan (AMD, Intel). Sans GPU, tout tourne sur le CPU (lentement).

### Installation

**Version prête à l'emploi (conseillée)** : télécharger `UEAssist-<version>-UE5.8-Win64.zip` dans les [Releases](https://github.com/busy-work0/UE-Assist/releases), l'extraire dans `<Projet>/Plugins/` (on obtient `<Projet>/Plugins/UEAssist/UEAssist.uplugin`), puis passer à l'étape 4. Déjà compilé, llama.cpp et stable-diffusion.cpp (Vulkan) inclus, marche aussi avec un projet Blueprint.

**Depuis les sources** :

1. Cloner le dépôt dans le dossier `Plugins` du projet :
   ```
   cd <Projet>\Plugins
   git clone https://github.com/busy-work0/UE-Assist.git UEAssist
   ```
2. Télécharger les moteurs (builds officiels, empreintes SHA-256 vérifiées ; trop gros pour Git) :
   ```
   powershell -ExecutionPolicy Bypass -File UEAssist\Tools\Get-LlamaCpp.ps1
   powershell -ExecutionPolicy Bypass -File UEAssist\Tools\Get-StableDiffusionCpp.ps1
   ```
   - llama.cpp [b12810](https://github.com/ggml-org/llama.cpp/releases/tag/b12810) : `win64-cuda` (NVIDIA, environ 800 Mo) et `win64-vulkan` (toutes cartes, environ 90 Mo). `-Build vulkan` pour Vulkan seul.
   - stable-diffusion.cpp (optionnel, images locales) : Vulkan par défaut (environ 90 Mo) ; `-Build cuda` pour la version CUDA, plus rapide sur NVIDIA (environ 1 Go).
3. Ouvrir le projet : Unreal propose de compiler le plugin. Il active aussi `Python Editor Script Plugin` et `Toolset Registry`.
   Sur une machine avec 16 Go de RAM, limiter UBT à 2 compilations parallèles (`%APPDATA%\Unreal Engine\UnrealBuildTool\BuildConfiguration.xml`).
4. Au premier lancement, **l'assistant de configuration** s'ouvre (aussi via le bouton `Assistant`) : GPU, RAM, llama.cpp, choix du modèle (avec une estimation « tient dans la VRAM ») et étalonnage optionnel, jeu de règles (**Prudent**, **Standard** ou **Libre**), dossier où l'IA peut écrire, autorisation des fournisseurs en ligne. Boutons `Mettre à jour llama.cpp` et `Installer la génération d'images`.
5. Ouvrir **Tools > UE Assist**. Pour essayer les actions Unreal sans risque : bouton `Niveau bac à sable`.

Pour utiliser le plugin dans plusieurs projets sans le recopier, le placer dans `Engine/Plugins/`.

### Le panneau

| Élément | Rôle |
|---|---|
| **Moteur** | `Local`, `En ligne` (bloqué tant que le projet ne l'autorise pas), `Auto (scores)` si activé |
| **Type** | `Texte / Code` (chat), `Agent (outils)`, `Actions Unreal`, `Script Python`, `Code C++`, `Image`, `Vidéo`, `Modèle 3D` |
| **Rôle** (local, texte) | `Auto`, `Planificateur`, `Codeur`, `Équipe locale` (plan puis code, même modèle) |
| **Modèle / Profil** | modèle GGUF actif (`[vision]` s'il a un projecteur) ; `Importer...` pour un dossier de modèles, `Parcourir...` pour un fichier n'importe où ; profil `Rapide`, `Équilibré` ou `Qualité` |
| `?` | à propos : version, licence, extensions chargées, état d'UE Assist Pro |
| `Joindre...` / `Retirer` | pièces jointes du prochain message |
| `Nouvelle conversation` | le modèle oublie les échanges précédents (ils restent dans l'Historique) |
| `LANCER` / `AJOUTER À LA FILE` | envoie le message, ou le met en file si une tâche tourne |
| `PLAN SEUL` | plan, invariants et tests, sans implémentation |
| `APPLIQUER` / `REJETER` | décision sur la proposition affichée |
| `ANNULER` | arrête la tâche en cours (la file continue) |
| `PAUSE` / `REPRENDRE` | la tâche en cours se termine, les suivantes attendent |
| Onglet **Historique** | toutes les tâches : `Voir` (rouvre aussi la conversation), `Retirer`, `Relancer`, `En ligne` (escalade), `Restaurer` (code) ; scores ; rapport des assets IA |

### Chat et pièces jointes

- Chaque message `Texte / Code` reçoit l'historique de la conversation. Quand il devient trop long pour le contexte du modèle, les échanges les plus anciens sont retirés en premier (réglage *Chat > Taille max de l'historique*).
- **Documents et code** (`.txt .md .json .ini .csv .log .xml .yaml .cpp .h .cs .py .usf...`) : le texte est ajouté au message (60 000 caractères max par fichier).
- **Images** (`.png .jpg .webp .gif`, 8 Mo max) : lues par un modèle vision local (voir ci-dessous) ou en ligne (Claude, modèles OpenAI vision).
- **PDF** (20 Mo max) : lus en ligne par Anthropic et l'API officielle d'OpenAI. En local, exporte-les d'abord en `.txt` ou `.md`.
- Le panneau prévient quand une image est jointe à un modèle local qui ne sait pas la lire.

### Mode agent

En `Agent (outils)`, la demande devient un objectif : le modèle choisit un outil, voit le résultat, puis continue jusqu'à la réponse finale (15 étapes max, réglage *Agent*). Le déroulé s'affiche dans la sortie : `[n] réflexion -> appel <- résultat`.

Chaque écriture de l'agent est demandée **dans le panneau**, sans fenêtre bloquante : un encadré montre en entier ce qui va changer et dans quel niveau, avec `Appliquer` et `Refuser`. L'éditeur reste utilisable pendant que l'agent attend (une notification le signale si le panneau est caché) ; si ce qui est visé change entre-temps, ou si un autre niveau est ouvert, la question est reposée avec le nouveau texte. Après la tâche, ou après `ANNULER`, **`DÉFAIRE LA TÂCHE`** défait en une fois toutes ses modifications du niveau, tant que ce sont les plus récentes : sinon rien n'est touché et le panneau dit pourquoi. Ctrl+Y les refait une à une. Le même bouton sert pour un plan ou un script appliqué, et l'Historique a une action `Défaire`, pendant la session de l'éditeur en cours.

| Outils | Effet | Contrôle |
|---|---|---|
| `get_level_info`, `list_actors`, `get_actor`, `list_assets`, `list_files`, `read_file` | lire le niveau, les acteurs (propriétés et composants avec leurs valeurs), les assets, les fichiers du projet | lecture seule ; pas de `Saved`, `Intermediate`, `Binaries`, ni de chemin hors du projet |
| `set_property` | change une propriété éditable d'un acteur ou d'un composant (`LightComponent.Intensity`, `Root.RelativeScale3D`...), au format texte d'Unreal | racines autorisées, confirmation selon les règles, Ctrl+Z |
| `transform_actor`, `delete_actor` | déplacer / tourner / mettre à l'échelle, supprimer | idem ; suppression toujours confirmée et soumise à la règle « suppressions » |
| outils de niveau (`place_grid`, `setup_lighting`...) | les outils typés des plans d'actions | validation et confirmation des plans |
| `run_python` | tout ce que l'API Python de l'éditeur permet (assets, matériaux, géométrie procédurale...) | règle « scripts Python », script affiché, toujours confirmé s'il contient un motif risqué |
| `console_command` | commandes console (`stat`, `r.*`...) | toujours confirmé ; `quit`, `open`, `transaction`, enchaînements... interdits |

Le moteur de l'agent est conçu pour rester fiable avec un modèle local :
- chaque réponse est un JSON **contraint par un schéma** (une variante par outil, arguments fermés) : le modèle ne peut ni inventer un outil ni oublier un argument ;
- la mémoire de travail tient dans le contexte : les réflexions et appels sont gardés en entier, les résultats se partagent le reste par **remplissage (water-filling) avec un poids λ^âge** (λ = 0,7), les plus récents gardant le plus de détails ;
- un appel identique à un précédent (similarité de Jaccard ≥ 0,9 sur ses arguments normalisés) n'est pas relancé ; trois échecs ou répétitions de suite, ou la dernière étape, forcent la réponse finale ;
- **choix des outils** : avec un modèle local faible, l'agent ne voit que les outils utiles à la demande, classés par **BM25** (nom, description et arguments de chaque outil, en français comme en anglais). Leur nombre suit la fiabilité mesurée p du modèle (modèle de choix de Luce) : k = N × cote(p) / cote(0,75), avec cote(p) = p / (1 − p), et au moins 6. Les outils déjà appelés ou cités restent visibles, et la liste ne fait que s'agrandir pendant une tâche. Le moteur en ligne et les modèles de 20B ou plus gardent tous les outils ;
- **chaque écriture est relue**, sans appel de modèle : le résultat se termine par `Vérifié : ...`, `Écart : demandé 8, lu 3.14 (...)` ou `Non vérifiable : ...` (Python, commandes console). Propriétés comparées nombre par nombre (tolérance relative 10⁻⁴), rotations par l'angle entre quaternions, acteurs créés recomptés, suppression contrôlée sur l'acteur lui-même. Le modèle peut ainsi se corriger ; un écart n'est jamais compté comme un échec (l'écriture reste faite et annulable).

Avec un petit modèle local, l'agent se trompe plus souvent d'outil, même avec ces garde-fous : un modèle de 14B ou plus, ou le moteur en ligne, donne de bien meilleurs résultats.

### Modèles compatibles

**Texte et code (local)** : toute famille que llama.cpp lit en GGUF, en version *instruct* : Llama, Qwen, Mistral, Gemma, Phi, DeepSeek, GLM, Granite, OLMo... y compris les modèles MoE et « thinking ».
- Un modèle trop récent pour le llama.cpp du plugin (« unknown model architecture ») est signalé clairement : bouton `Assistant > Mettre à jour llama.cpp`, ou `Tools\Get-LlamaCpp.ps1 -Tag latest`, ou un autre `llama-server.exe` dans les réglages.
- Les modèles *base* (non instruct) ne suivent pas les consignes : à éviter.

**Vision (local)** : un modèle vision avec son fichier `mmproj*.gguf` **dans le même dossier** (Gemma 3, Qwen2.5-VL / Qwen3-VL, Mistral Small 3.x, MiniCPM-V, LLaVA...). Le projecteur est trouvé et chargé automatiquement (réglage *Local > Vision* pour en choisir un autre). S'il ne correspond pas au modèle, le modèle est relancé sans la vision.

**Images (local)** : un modèle dans *Réglages > Média > Image locale* :
- en un seul fichier (`.safetensors`, `.gguf`, `.ckpt`) : Stable Diffusion 1.x/2.x, SDXL, SD-Turbo, SDXL-Turbo ;
- en plusieurs fichiers (section *Avancé* : modèle de diffusion, VAE, encodeurs CLIP-L / T5-XXL / LLM) : SD3.5, Flux, Chroma, Qwen-Image, Z-Image...
- Taille, étapes et CFG se règlent au même endroit (SD-Turbo : 512x512, 4 étapes, CFG 1). Chaque image est importée en texture `T_AI_*` sous `<racine>/Generated/Images` et tracée dans `UE_ASSIST/ai_assets.json`.

**Importer un dossier** (`Importer...`) : chaque fichier est reconnu par son **contenu** (noms des tenseurs), pas par son nom : modèle de texte, projecteur vision, modèle image complet (SD/SDXL), modèle de diffusion (Flux, SD3, Qwen-Image, Z-Image), VAE, encodeurs CLIP-L / T5 / LLM. Le plugin range chaque modèle avec ses composants (le projecteur du même dossier, les fichiers d'un modèle image), montre le résultat, puis remplit les réglages après confirmation : taille, étapes et CFG adaptés à la famille (Turbo, Lightning, Schnell : 4 étapes, CFG 1). Seuls les en-têtes sont lus (quelques Mo au plus par fichier).

**Étalonnage** (`Assistant > Étalonner le modèle`) : trois petits tests d'agent sur le vrai modèle (format de réponse, choix d'outil avec ses arguments, réponse finale), sans rien exécuter dans Unreal. La fiabilité est estimée par la règle de Laplace, (réussites + 1) / (essais + 2), qui ne conclut jamais 0 % ou 100 % sur trois essais ; la vitesse est mesurée. Le profil (taille, vision, raisonnement, contexte, fiabilité, vitesse) est gardé pour ce fichier sur ce PC (dossier utilisateur, hors projet) et oublié si le fichier change. L'agent et les extensions le reçoivent à chaque étape.

**Apprentissage en usage réel** (automatique) : chaque tâche agent sur un modèle local affine son profil. Chaque réponse compte comme un essai de *format* (étape JSON valide), chaque appel d'outil comme un essai d'*outil* (sans erreur, pas une répétition, et « Vérifié » quand une relecture a eu lieu). Un refus de ta part ou un niveau non modifiable ne compte pas contre le modèle. L'estimation reste (réussites + 1) / (essais + 2), mais les essais s'oublient avec un facteur 0,98 par observation : la mémoire équivaut à 50 essais, donc une mise à jour de llama.cpp ou un changement de réglages se voit en quelques tâches. Le profil est enregistré une fois, à la fin de chaque tâche ; un nouvel étalonnage ne l'efface pas.

**Qualité des petits modèles** : un modèle sous 7B charge et répond, mais rate plus souvent les plans, scripts et code. Le panneau le signale ; solutions : un modèle de 7B ou plus, le moteur `En ligne`, ou *Réglages > Équipe > Escalade automatique en ligne* (la même demande repart en ligne quand le local échoue, si le projet l'autorise et qu'une clé est configurée).

### Mémoire : GPU, RAM et disque

Rien n'est jamais bloqué faute de mémoire : le plugin répartit le modèle pour qu'il passe, quitte à être lent.

- Autant de couches que possible sur le GPU (en gardant une marge pour Unreal), le reste en RAM. Le fichier GGUF est « mappé » : ce qui ne tient ni en VRAM ni en RAM est relu depuis le disque à la demande.
- Avant le chargement, le plugin estime la répartition (Go sur le GPU / en RAM / lus depuis le disque) et la **vitesse** (tokens/s, durée d'une réponse de 300 tokens). L'assistant l'affiche pour chaque modèle ; le panneau la rappelle.
- Si le modèle sera lent (lecture depuis le disque, ou moins de 2 tokens/s estimés), une fenêtre montre l'estimation et demande s'il faut **continuer quand même** (une fois par modèle et par session ; réglage *Local > Prévenir avant de charger un modèle lent*). Oui : le modèle se charge et fonctionne lentement. Non : rien n'est chargé, tu choisis un autre modèle ou le moteur en ligne.
- Une fois chargé, la vitesse réelle mesurée remplace l'estimation.

```
budget      = VRAM libre - marge Unreal - buffers de calcul (350 Mo + 0,03 Mo par token de contexte) - projecteur vision
par couche  = taille moyenne d'une couche + cache KV
couches GPU = clamp(floor(budget / par couche), 0, nb_couches)
threads     = coeurs physiques - 2
```

- Le plugin essaie le build CUDA puis Vulkan et garde le premier qui voit un GPU (une carte dédiée avant un GPU intégré), sinon le CPU.
- Si le chargement manque de mémoire : contexte ÷ 2, puis cache KV q8_0, puis -25 % de couches, puis CPU.
- Profil `Rapide` (contexte 4096, cache KV q8_0, flash attention) pour les petits PC ; MoE : option `--n-cpu-moe` conseillée.
- Le modèle est déchargé pendant Play In Editor, et avant une génération d'image locale (réglage), puis rechargé à la demande suivante.
- Images locales : stable-diffusion.cpp place les poids sur le GPU, puis en RAM, puis sur le disque selon la mémoire libre. Si la mémoire manque quand même, le plugin réessaie tout seul, de plus en plus lentement : poids en RAM, puis encodeurs et VAE sur le CPU, puis tout sur le CPU ; le niveau qui a marché est réutilisé ensuite. La durée de la génération précédente est affichée comme estimation.

**Décodage spéculatif** (automatique, *Local > Avancé > Décodage spéculatif* pour le désactiver) : quand le modèle tient **entièrement** en VRAM, le plugin cherche dans son dossier (et les modèles récents) un petit modèle du **même vocabulaire** et d'au plus 1/8 des paramètres (ex. Qwen2.5-0.5B pour Qwen2.5-14B). Ce « brouillon » propose g tokens que le grand modèle vérifie en un seul passage : le texte est exactement le sien, mais il arrive plus vite. Avec a l'acceptation d'un token et c le coût relatif du brouillon, une étape produit E = (1 − a^(g+1)) / (1 − a) tokens pour un coût 1 + g·c ; le plugin prend le g qui maximise E / (1 + g·c), en partant de a = 0,6 puis de l'acceptation mesurée. Il n'est activé que si le gain attendu dépasse ×1,2 et s'il tient en VRAM **à côté du modèle entier** (le modèle ne perd jamais une couche), jamais avec la vision. Si llama-server le refuse, le modèle est relancé sans lui.

### Jeux de règles

*Paramètres du projet > Plugins > UE Assist - Règles du projet* (fichier `Config/DefaultEditor.ini`, partagé avec l'équipe).

| | Prudent | Standard | Libre |
|---|---|---|---|
| Confirmation avant écriture | oui | oui | non (suppressions toujours confirmées) |
| Suppressions | non | oui | oui |
| Scripts Python / code C++ | non | oui | oui |
| Confirmation avant compilation | oui | oui | non |
| Corrections automatiques | proposées | proposées | appliquées (sauf script à motif risqué) |
| Acteurs max / exécutions max par tâche | 100 / 2 | 200 / 3 | 500 / 3 |

Les règles dures (validation des plans, des chemins, du routage) sont appliquées par le code, quoi que propose le modèle. Modifier une règle à la main passe en « Personnalisé ».

### Scripts Python et code C++

- **Script Python** : le modèle répond `{summary, script}` (sortie JSON contrainte) avec un mémo d'API UE 5.8 vérifié par les tests. Le script s'affiche avec des avertissements (subprocess, suppression d'assets, réseau...), puis `APPLIQUER` l'exécute dans une transaction. Une exception renvoie l'erreur au modèle, jusqu'à la limite d'exécutions.
- **Code C++** : le modèle peut lire jusqu'à 8 fichiers source, puis écrit des fichiers complets. Les chemins sont vérifiés (dossiers autorisés, `.h/.hpp/.cpp/.inl` uniquement, jamais `Build.cs`, `Target.cs`, `.uproject`, `Intermediate`, `Binaries`). `APPLIQUER` sauvegarde les originaux dans `Saved/UE_ASSIST/backups/<tâche>`.
- **Compilation** : Live Coding sans fermer l'éditeur quand seuls des `.cpp` existants changent ; sinon l'éditeur enregistre ton travail, se ferme, compile (`Resources/Scripts/UEAssist-Rebuild.ps1`), se rouvre et reprend la tâche. Les erreurs du compilateur repartent au modèle, qui ne peut réécrire que les fichiers de la tâche ou cités par le compilateur.
- `Restaurer` (Historique) remet les fichiers d'origine et supprime ceux créés par la tâche.

### Fournisseurs en ligne (optionnels)

1. Dans les règles du projet, cocher *Autoriser les fournisseurs en ligne*.
2. Clés API : bouton `Clés API...` du panneau (coffre d'identifiants Windows, `UE_ASSIST/<NOM>`) ou variable d'environnement du même nom. Jamais dans le projet.
3. **Anthropic** : modèle par défaut `claude-opus-5-5`, streaming, prompt système en cache, sorties JSON contraintes, images et PDF, repli serveur en cas de refus (`fallbacks`).
4. **Compatible OpenAI** : URL de base + identifiant de modèle (OpenAI, OpenRouter, Mistral, DeepSeek, Groq...).
5. Budget de session (requêtes max) et coût calculé à partir des champs `usage`.
6. **Médias** : fichiers JSON dans `Resources/Providers/` (un fichier de même `id` dans `<Projet>/UE_ASSIST/providers/` le remplace). Chaque job est confirmé (il est facturé) puis importé. Vérifie les conditions d'utilisation de chaque service pour les droits sur les contenus générés.

### Outils Unreal et agents externes

| Outil | Effet |
|---|---|
| `place_grid`, `scatter_shapes`, `create_floor` | formes de base en grille, dispersion déterministe, sol |
| `setup_lighting` | soleil + sky light + brouillard (`day`, `sunset`, `night`) |
| `create_sandbox_level`, `run_smoke_test` | niveau bac à sable, test rapide |
| `compile_blueprints` | compile les Blueprints et liste ceux en erreur |
| `clear_ai_actors` | supprime les acteurs taggés `UE_ASSIST` (toujours confirmé) |
| `save_current_level` | sauvegarde après la transaction |

Ces outils sont enregistrés dans le Toolset Registry sous le nom `UEAssist`. Toute écriture demandée par un agent externe est confirmée, quel que soit le jeu de règles.

### Réglages

- **UE Assist** (par utilisateur, `Saved/Config`, jamais versionné) : chemins, modèles, profil, vision, chat, en ligne, médias, image locale, revue, Live Coding.
- **UE Assist - Règles du projet** (partagé, `Config/DefaultEditor.ini`) : jeu de règles, dossiers autorisés, règles envoyées au modèle.

### Tests

```
Tools\run_tests.ps1 -Project <x.uproject>                          # unitaires + fournisseurs simulés (sans modèle ni réseau)
Tools\run_tests.ps1 -Project <x.uproject> -Model <modèle.gguf>     # + vrai modèle local : plan, texte, chat avec mémoire, vision, agent, étalonnage, boucle Python
Tools\run_tests.ps1 -Project <x.uproject> -ImageModel <sd.gguf>    # + génération d'image locale importée en texture
Tools\run_cpp_loop_test.ps1 -Project <x.uproject> -Model ...       # boucle C++ par compilation hors éditeur
Tools\run_live_coding_test.ps1 -Project <x.uproject> -Model ...    # boucle C++ par Live Coding
```

Le projet hôte doit être un projet C++ dont le module principal porte le nom du projet. Les tests utilisent leur propre file (`UEA-TEST-*`). `Tools/mock_providers.py` simule Anthropic, OpenAI et les services de médias en local.

### Preuve de concept sans C++ (`ServicePoc/`)

Piste expérimentale : le « cerveau » dans un service Python externe, Unreal n'exécutant que des outils autorisés.
1. Dans l'éditeur (Output Log > Cmd) : `py "<Projet>/Plugins/UEAssist/ServicePoc/editor_bridge.py"`.
2. Renseigner `model` dans `ServicePoc/poc_config.json` (les champs vides prennent les valeurs par défaut du plugin), puis lancer `ue_assist_service.py` avec le Python d'Unreal et ouvrir `http://127.0.0.1:8765`.

### Limites connues

- Fournisseurs en ligne, Meshy et Seedance testés uniquement contre le serveur simulé : formats d'API à confirmer avec une vraie clé.
- Pas de PDF en local (exporter en texte) ; pas de vidéo ni de 3D en local.
- Agent : il n'écrit que dans les niveaux placés sous les racines autorisées (à élargir dans les règles du projet pour tes vrais niveaux) ; chaque écriture est une transaction séparée (Ctrl+Z annule une étape, `DÉFAIRE LA TÂCHE` toute la tâche, tant que l'éditeur reste ouvert et qu'aucun autre niveau n'est ouvert, ce qui vide l'historique d'annulation) ; avec un gros modèle local partiellement en RAM, une étape peut prendre plusieurs minutes.
- Image locale : un processus par image, le modèle image est rechargé à chaque génération.
- L'estimation de VRAM de l'assistant utilise `nvidia-smi` : sur une carte AMD ou Intel elle annonce le CPU, alors qu'au chargement le build Vulkan voit la carte. Le build Vulkan n'a été essayé que sur une carte NVIDIA.
- Le coût des lectures de cache est estimé à 10 % du prix d'entrée, quel que soit le modèle.

### Sécurité

UE Assist tourne dans l'éditeur, avec accès à ton projet : il est conçu pour qu'un modèle, un fichier ou un projet piégé ne puisse rien faire sans toi.
- **Clés API** : rangées dans le coffre Windows, jamais dans le projet. Une clé n'est envoyée qu'à la machine elle-même, aux serveurs officiels (Anthropic, OpenAI) ou à un serveur que tu as approuvé ; tout autre serveur demande une confirmation qui nomme la clé et le serveur. La liste des serveurs approuvés est rangée hors des projets (dossier utilisateur), donc un projet ne peut pas la préremplir.
- **Injection de consignes** : ce que l'agent lit (fichiers, noms, assets, pièces jointes) est présenté au modèle comme des données, jamais comme des ordres ; et **chaque écriture de l'agent est confirmée**, quel que soit le jeu de règles, scripts Python compris.
- **Serveur local** : llama-server n'écoute que sur 127.0.0.1 et exige une clé aléatoire différente à chaque lancement : les autres programmes du PC ne peuvent pas l'utiliser.
- **Projet** : lecture limitée au dossier du projet (ni `Saved`, ni `Binaries`, ni chemin extérieur), écriture limitée aux racines et dossiers autorisés, commandes console dangereuses bloquées, tout s'annule avec Ctrl+Z.
- **Téléchargements** : llama.cpp et stable-diffusion.cpp viennent des releases officielles, empreintes SHA-256 vérifiées.
- **Extensions** : une extension est un plugin compilé, avec les mêmes droits que tout plugin Unreal ; n'installe que des extensions de confiance. Ses outils d'écriture passent quand même par les confirmations d'UE Assist.

**Signaler une faille** : en privé, via l'onglet *Security > Report a vulnerability* du dépôt GitHub (ne pas ouvrir d'Issue publique).

### Étendre UE Assist (API d'extension)

Un autre plugin peut ajouter des outils à l'agent ou fournir sa propre politique d'agent (choix des outils, règles supplémentaires, nombre d'étapes), sans modifier UE Assist. Il implémente `IUEAssistExtension` (`Source/UEAssistEditor/Public/Extension/UEAssistExtension.h`) et s'enregistre au démarrage de son module :

```cpp
IModularFeatures::Get().RegisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &MyExtension);
```

Les outils d'écriture d'une extension passent toujours par la sécurité d'UE Assist (règles du projet, confirmation, transaction annulable) ; une extension ne peut ni remplacer un outil intégré ni contourner les règles. La politique d'agent reçoit le profil du modèle local (`FUEAssistAgentContext::Profile`) pour s'adapter à sa taille et à sa fiabilité mesurée. Sans extension, la politique intégrée choisit les outils comme décrit plus haut ; une politique d'extension peut réutiliser ce classement (`UEAssist::ToolRanking::Select` et `ToolBudget`, `Source/UEAssistEditor/Public/AI/UEAssistToolRanking.h`).

Un outil d'écriture d'extension peut fournir `Verify` (relecture après écriture, avec les comparaisons de `UEAssist::Verify`, `Source/UEAssistEditor/Public/Tools/UEAssistVerify.h`) : son verdict termine le résultat. Sans lui, l'écriture compte comme non vérifiable.

### Feuille de route et version Pro (prévue)

UE Assist restera gratuit et open source. Prévu pour la version publique :
- **0.8** (faite) : API d'extension, profils de modèles avec étalonnage, import d'un dossier de modèles qui range chaque modèle avec ses composants, rubrique « À propos » avec détection du module Pro.
- **0.9** (faite) : agent qui s'adapte à chaque modèle (choix des outils selon la demande, vérification après chaque écriture, apprentissage de la fiabilité), décodage spéculatif avec un modèle brouillon trouvé automatiquement.
- **1.0** (en cours) : interface revue (confirmations de l'agent dans le panneau et « Défaire la tâche » : faits), puis version stable après les tests réels.

Une **version Pro**, payante, est envisagée pour plus tard : un module séparé qui se branche sur l'API d'extension, avec un moteur d'agent renforcé et des outils pour les studios (graphes Blueprint, matériaux, animation et Sequencer, équipe d'agents, connaissance de tout le projet, connecteurs de studio, support prioritaire). Rien de ce qui est gratuit aujourd'hui ne deviendra payant. Les retours sur la version publique (Issues, Discussions) guident les deux.

### Développement

UE Assist est conçu et dirigé par **busy-work0**. Une grande partie du code a été écrite avec l'assistance de l'IA **Claude** (Anthropic), puis testée et validée par l'auteur.

### Mettre à jour, nettoyer, désinstaller

- **Mettre à jour le plugin** : remplacer le dossier `UEAssist` par celui d'une nouvelle [Release](https://github.com/busy-work0/UE-Assist/releases) (ou `git pull` puis recompiler).
- **Mettre à jour les moteurs** : `Assistant > Mettre à jour llama.cpp`, ou `Tools\Get-LlamaCpp.ps1 -Tag latest` et `Tools\Get-StableDiffusionCpp.ps1 -Tag latest`.
- **Données du plugin dans un projet** : `Saved/UE_ASSIST` (tâches, journaux, sauvegardes de code, images générées) et `UE_ASSIST/` (mémoire du projet, fournisseurs, provenance des assets). Les assets importés sont sous `<racine>/Generated`.
- **Désinstaller** : désactiver le plugin, supprimer `Plugins/UEAssist`, puis, si tu le souhaites, les dossiers ci-dessus. Les clés API restent dans le coffre Windows sous `UE_ASSIST/<NOM>` (à retirer depuis le Gestionnaire d'identification Windows).
- **Dépôt source propre** : `git clean -fdX` retire les sorties de compilation et les moteurs téléchargés ; les scripts de `Tools/` les réinstallent.

### Licences

- Code du plugin : licence [MIT](LICENSE).
- llama.cpp / ggml : MIT ([ThirdParty/llama.cpp/LICENSE-llama.cpp](ThirdParty/llama.cpp/LICENSE-llama.cpp)) ; stable-diffusion.cpp : MIT (notices installées avec le build). Téléchargés depuis les releases officielles par les scripts de `Tools/`.
- Runtime OpenMP de LLVM (`libomp.dll`) : Apache 2.0 avec exceptions LLVM. Runtime CUDA et cuBLAS de NVIDIA (builds CUDA) : redistribuables selon le [contrat de licence du CUDA Toolkit](https://docs.nvidia.com/cuda/eula/).
- Les modèles (texte, vision, image) ne sont pas fournis : chacun a sa propre licence, à respecter, notamment pour l'usage commercial.
- Unreal Engine et Unreal sont des marques d'Epic Games. Ce projet n'est ni affilié à Epic Games, ni approuvé par Epic Games. Son utilisation avec Unreal Engine est soumise au contrat de licence d'Unreal Engine.

---

## English

### What's new in 0.9 (in short)

- **The agent adapts to your model**: with a small local model it only sees the tools that fit your request, so it picks the wrong tool less often. Nothing to set.
- **Every change is read back**: each write tool result ends with `Vérifié`, `Écart` or `Non vérifiable` (verified, mismatch, not verifiable). A mismatch undoes nothing: Ctrl+Z still works.
- **The plugin learns your model**: every agent task updates its measured reliability, on its own.
- **Faster answers (speculative decoding)**, only when your model fits **entirely** in graphics memory, without vision, and a small model of the same family sits in the same folder (e.g. Qwen2.5-0.5B next to Qwen2.5-14B). The output text is exactly the same. Otherwise nothing changes. Can be turned off: *Local > Avancé*.

Details: [Agent mode](#agent-mode) and [Memory: GPU, RAM and disk](#memory-gpu-ram-and-disk).

### What it does

- **Chat with memory**: in `Texte / Code` (text/code), the conversation goes on from one message to the next (the model remembers earlier exchanges). `Nouvelle conversation` starts over; the History tab reopens an old conversation.
- **Attachments**: images, PDF, text documents and code files, sent as references with the message (and with plans, scripts and code).
- **Agent mode**: in `Agent (outils)`, the model reads the level, actors, assets and project files, then acts by itself with the editor tools (properties as in the Details panel, transforms, level tools, Python, console), step by step. Every write follows the project rules.
- **Local by default**: GGUF models served by `llama-server` (llama.cpp), tuned automatically for the PC. **Vision** models read attached images (their `mmproj` projector is loaded automatically). No request leaves the machine unless the project allows it.
- **Images generated locally** with stable-diffusion.cpp (Stable Diffusion 1.x/2.x, SDXL, SD-Turbo, SD3.5, Flux, Qwen-Image, Z-Image...), imported as textures.
- **Online when you choose it**: Anthropic (Claude), any OpenAI-compatible provider, and image, video or 3D services described in JSON (examples included: Seedance, Meshy).
- **Nothing is applied without you**: Unreal action plans, Python scripts and C++ code are shown first (a diff for code), then applied with `APPLIQUER`, in one undoable transaction (Ctrl+Z) or with a backup copy.
- **Bounded automatic fixes**, then optional automatic online escalation when the local model cannot make it.
- **Persistent task queue** with `PAUSE` / `REPRENDRE` (resume) and `ANNULER` (cancel), project memory, measured success scores.
- **External agents**: the plugin tools are published in the UE 5.8 Toolset Registry (Unreal MCP server, Epic's AI Assistant), with the same validation.

The editor UI is in French.

### Requirements

- Windows 10/11 x64, Unreal Engine **5.8** (Blueprint or C++ project).
- To build from source only: a **C++** project and Visual Studio 2022 with the C++ tools for Unreal.
- A GGUF model (see [Compatible models](#compatible-models)). No model is included.
- Recommended GPU: NVIDIA (CUDA), or any Vulkan card (AMD, Intel). Without a GPU, everything runs on the CPU (slowly).

### Installation

**Ready-to-use build (recommended)**: download `UEAssist-<version>-UE5.8-Win64.zip` from the [Releases](https://github.com/busy-work0/UE-Assist/releases), extract it into `<Project>/Plugins/` (you get `<Project>/Plugins/UEAssist/UEAssist.uplugin`), then go to step 4. Precompiled, llama.cpp and stable-diffusion.cpp (Vulkan) included, works with Blueprint projects too.

**From source**:

1. Clone the repository into the project's `Plugins` folder:
   ```
   cd <Project>\Plugins
   git clone https://github.com/busy-work0/UE-Assist.git UEAssist
   ```
2. Download the engines (official builds, SHA-256 checked; too large for Git):
   ```
   powershell -ExecutionPolicy Bypass -File UEAssist\Tools\Get-LlamaCpp.ps1
   powershell -ExecutionPolicy Bypass -File UEAssist\Tools\Get-StableDiffusionCpp.ps1
   ```
   - llama.cpp [b12810](https://github.com/ggml-org/llama.cpp/releases/tag/b12810): `win64-cuda` (NVIDIA, about 800 MB) and `win64-vulkan` (any GPU, about 90 MB). `-Build vulkan` for Vulkan only.
   - stable-diffusion.cpp (optional, local images): Vulkan by default (about 90 MB); `-Build cuda` for the CUDA build, faster on NVIDIA (about 1 GB).
3. Open the project: Unreal offers to build the plugin. It also enables `Python Editor Script Plugin` and `Toolset Registry`.
   On a 16 GB RAM machine, limit UBT to 2 parallel compile actions (`%APPDATA%\Unreal Engine\UnrealBuildTool\BuildConfiguration.xml`).
4. On first launch, the **setup assistant** opens (also from the `Assistant` button): GPU, RAM, llama.cpp, model choice (with a "fits in VRAM" estimate) and optional calibration, rule preset (**Prudent**, **Standard** or **Libre**), folder the AI may write to, online providers. Buttons to update llama.cpp and install local image generation.
5. Open **Tools > UE Assist**. To try Unreal actions safely: the `Niveau bac à sable` (sandbox level) button.

To use the plugin in several projects without copying it, put it in `Engine/Plugins/`.

### The panel

| Item | Purpose |
|---|---|
| **Moteur** (engine) | `Local`, `En ligne` (online, blocked until the project allows it), `Auto (scores)` when enabled |
| **Type** | text/code (chat), agent (tools), Unreal actions, Python script, C++ code, image, video, 3D model |
| **Rôle** (local, text) | auto, planner, coder, local team (plan then code, same model) |
| **Modèle / Profil** | active GGUF model (`[vision]` when it has a projector); `Importer...` for a folder of models, `Parcourir...` for a file anywhere; `Rapide` / `Équilibré` / `Qualité` profile |
| `?` | about: version, license, loaded extensions, UE Assist Pro status |
| `Joindre...` / `Retirer` | attachments of the next message |
| `Nouvelle conversation` | the model forgets earlier exchanges (they stay in the History) |
| `LANCER` / `AJOUTER À LA FILE` | send the message, or queue it when a task is running |
| `PLAN SEUL` | plan, invariants and tests only |
| `APPLIQUER` / `REJETER` | apply or reject the shown proposal |
| `ANNULER` | stop the running task (the queue goes on) |
| `PAUSE` / `REPRENDRE` | the running task finishes, the next ones wait |
| **Historique** tab | every task: view (also reopens the conversation), remove, retry, escalate online, restore code files; scores; AI asset report |

### Chat and attachments

- Each text/code message gets the conversation history. When it grows too long for the model context, the oldest exchanges go first (setting *Chat > history size*).
- **Documents and code** (`.txt .md .json .ini .csv .log .xml .yaml .cpp .h .cs .py .usf...`): the text is added to the message (60,000 characters max per file).
- **Images** (`.png .jpg .webp .gif`, 8 MB max): read by a local vision model (see below) or online (Claude, OpenAI vision models).
- **PDF** (20 MB max): read online by Anthropic and the official OpenAI API. Locally, export them to `.txt` or `.md` first.
- The panel warns when an image is joined for a local model that cannot read it.

### Agent mode

In `Agent (outils)`, the request becomes a goal: the model picks a tool, sees the result, and goes on until its final answer (15 steps max, *Agent* setting). The run is shown in the output: `[n] thought -> call <- result`.

Every agent write is asked **in the panel**, with no blocking dialog: a box shows in full what will change and in which level, with `Appliquer` (apply) and `Refuser` (refuse). The editor stays usable while the agent waits (a notification says so when the panel is hidden); if its target changes meanwhile, or another level is opened, the question is asked again with the new text. After the task, or after `ANNULER`, **`DÉFAIRE LA TÂCHE`** (undo the task) undoes all its level changes at once, as long as they are the most recent ones: otherwise nothing is touched and the panel says why. Ctrl+Y redoes them one at a time. The same button works for an applied plan or script, and the history has a `Défaire` (undo) action, during the current editor session.

| Tools | Effect | Control |
|---|---|---|
| `get_level_info`, `list_actors`, `get_actor`, `list_assets`, `list_files`, `read_file` | read the level, actors (properties and components with their values), assets, project files | read-only; no `Saved`, `Intermediate`, `Binaries`, nor paths outside the project |
| `set_property` | sets an editable property of an actor or component (`LightComponent.Intensity`, `Root.RelativeScale3D`...) in Unreal text format | allowed roots, confirmation per the rules, Ctrl+Z |
| `transform_actor`, `delete_actor` | move / rotate / scale, delete | same; deletion always confirmed and subject to the deletion rule |
| level tools (`place_grid`, `setup_lighting`...) | the typed tools of action plans | plan validation and confirmation |
| `run_python` | anything the editor Python API allows (assets, materials, procedural geometry...) | Python rule, script shown, always confirmed when it has a risky pattern |
| `console_command` | console commands (`stat`, `r.*`...) | always confirmed; `quit`, `open`, `transaction`, chaining... forbidden |

The agent engine is built to stay reliable with a local model:
- each answer is JSON **constrained by a schema** (one variant per tool, closed arguments): the model cannot invent a tool or drop an argument;
- the working memory fits the context: thoughts and calls are kept whole, results share the rest by **water-filling with weights λ^age** (λ = 0.7), the newest keeping the most detail;
- a call identical to an earlier one (Jaccard similarity ≥ 0.9 on its normalized arguments) is not run again; three failures or repeats in a row, or the last step, force the final answer;
- **tool selection**: with a weak local model, the agent only sees the tools relevant to the request, ranked by **BM25** (name, description and arguments of each tool, in French or English). How many follows the model's measured reliability p (Luce's choice model): k = N × odds(p) / odds(0.75), with odds(p) = p / (1 − p), and at least 6. Tools already called or mentioned stay visible, and the list only grows during a task. The online engine and 20B+ models keep every tool;
- **every write is read back**, with no model call: the result ends with `Vérifié : ...` (verified), `Écart : demandé 8, lu 3.14 (...)` (mismatch) or `Non vérifiable : ...` (Python, console commands). Properties are compared number by number (relative tolerance 1e-4), rotations by the angle between quaternions, created actors are recounted, a deletion is checked on the actor itself. The model can correct itself; a mismatch never counts as a failure (the write stays done and undoable).

With a small local model the agent picks the wrong tool more often, even with these safeguards: a 14B+ model, or the online engine, gives much better results.

### Compatible models

**Text and code (local)**: any family llama.cpp reads as GGUF, *instruct* versions: Llama, Qwen, Mistral, Gemma, Phi, DeepSeek, GLM, Granite, OLMo... MoE and "thinking" models included.
- A model too recent for the plugin's llama.cpp ("unknown model architecture") is reported clearly: `Assistant > Mettre à jour llama.cpp`, `Tools\Get-LlamaCpp.ps1 -Tag latest`, or another `llama-server.exe` in the settings.
- *Base* (non-instruct) models do not follow instructions: avoid them.

**Vision (local)**: a vision model with its `mmproj*.gguf` file **in the same folder** (Gemma 3, Qwen2.5-VL / Qwen3-VL, Mistral Small 3.x, MiniCPM-V, LLaVA...). The projector is found and loaded automatically (setting *Local > Vision* to pick another one). When it does not match the model, the model is restarted without vision.

**Images (local)**: a model in *Settings > Média > Image locale*:
- single file (`.safetensors`, `.gguf`, `.ckpt`): Stable Diffusion 1.x/2.x, SDXL, SD-Turbo, SDXL-Turbo;
- several files (*Avancé* section: diffusion model, VAE, CLIP-L / T5-XXL / LLM encoders): SD3.5, Flux, Chroma, Qwen-Image, Z-Image...
- Size, steps and CFG are set in the same place (SD-Turbo: 512x512, 4 steps, CFG 1). Each image is imported as a `T_AI_*` texture under `<root>/Generated/Images` and recorded in `UE_ASSIST/ai_assets.json`.

**Import a folder** (`Importer...`): each file is recognized by its **content** (tensor names), not its name: text model, vision projector, complete image model (SD/SDXL), diffusion model (Flux, SD3, Qwen-Image, Z-Image), VAE, CLIP-L / T5 / LLM encoders. The plugin groups each model with its components (the projector of the same folder, the files of an image model), shows the result, then fills the settings once confirmed: size, steps and CFG matched to the family (Turbo, Lightning, Schnell: 4 steps, CFG 1). Only headers are read (a few MB at most per file).

**Calibration** (`Assistant > Étalonner le modèle`): three short agent probes on the real model (answer format, tool choice with its arguments, final answer), nothing executed in Unreal. Reliability is estimated with Laplace's rule, (passes + 1) / (trials + 2), which never concludes 0% or 100% from three trials; speed is measured. The profile (size, vision, reasoning, context, reliability, speed) is kept for that file on this PC (user folder, outside projects) and dropped when the file changes. The agent and extensions receive it at every step.

**Learning from real use** (automatic): every agent task on a local model refines its profile. Each answer is a *format* trial (valid JSON step), each tool call a *tool* trial (no error, not a repeat, and "Vérifié" when a read-back ran). A refusal by you or a level that cannot be modified is not held against the model. The estimate is still (passes + 1) / (trials + 2), but trials fade with a factor of 0.98 per observation: the memory equals 50 trials, so a llama.cpp update or new settings show up within a few tasks. The profile is saved once, at the end of each task; a new calibration does not erase it.

**Small models**: a model under 7B loads and answers, but fails plans, scripts and code more often. The panel says so; options: a 7B+ model, the online engine, or *Settings > Équipe > Escalade automatique en ligne* (the same request goes online when the local model fails, if the project allows it and a key is set).

### Memory: GPU, RAM and disk

Nothing is ever blocked for lack of memory: the plugin splits the model so that it runs, even slowly.

- As many layers as possible on the GPU (keeping a margin for Unreal), the rest in RAM. The GGUF file is memory-mapped: what fits neither in VRAM nor in RAM is read from the disk on demand.
- Before loading, the plugin estimates the split (GB on the GPU / in RAM / read from the disk) and the **speed** (tokens/s, time for a 300-token answer). The setup assistant shows it for each model; the panel repeats it.
- When the model will be slow (disk reads, or under 2 tokens/s estimated), a dialog shows the estimate and asks whether to **continue anyway** (once per model and session; setting *Local > Prévenir avant de charger un modèle lent*). Yes: the model loads and runs slowly. No: nothing is loaded; pick another model or the online engine.
- Once loaded, the measured speed replaces the estimate.

```
budget     = free VRAM - Unreal margin - compute buffers (350 MB + 0.03 MB per context token) - vision projector
per layer  = average layer size + KV cache
GPU layers = clamp(floor(budget / per layer), 0, layer_count)
threads    = physical cores - 2
```

- The plugin tries the CUDA build, then Vulkan, and keeps the first one that sees a GPU (a discrete card before an integrated GPU), otherwise the CPU.
- When loading runs out of memory: context ÷ 2, then q8_0 KV cache, then -25 % layers, then CPU.
- `Rapide` profile (4096 context, q8_0 KV cache, flash attention) for small PCs; MoE: `--n-cpu-moe` advised.
- The model is unloaded during Play In Editor and before a local image generation (setting), then reloaded on the next request.
- Local images: stable-diffusion.cpp places weights on the GPU, then RAM, then disk depending on free memory. If memory still runs out, the plugin retries by itself, slower each time: weights in RAM, then text encoders and VAE on the CPU, then everything on the CPU; the level that worked is reused next time. The previous generation time is shown as an estimate.

**Speculative decoding** (automatic, *Local > Avancé > Décodage spéculatif* to turn it off): when the model fits **entirely** in VRAM, the plugin looks in its folder (and the recent models) for a small model with the **same vocabulary** and at most 1/8 of the parameters (e.g. Qwen2.5-0.5B for Qwen2.5-14B). This "draft" proposes g tokens that the large model checks in one pass: the text is exactly its own, but it arrives faster. With a the per-token acceptance and c the draft's relative cost, one step yields E = (1 − a^(g+1)) / (1 − a) tokens for a cost of 1 + g·c; the plugin picks the g that maximizes E / (1 + g·c), starting from a = 0.6, then the measured acceptance. It is enabled only if the expected gain is above ×1.2 and it fits in VRAM **next to the whole model** (the model never loses a layer), never with vision. If llama-server refuses it, the model is restarted without it.

### Rule presets

*Project Settings > Plugins > UE Assist - Règles du projet* (stored in `Config/DefaultEditor.ini`, shared with the team).

| | Prudent | Standard | Libre |
|---|---|---|---|
| Confirm before writing | yes | yes | no (deletions always confirmed) |
| Deletions | no | yes | yes |
| Python scripts / C++ code | no | yes | yes |
| Confirm before building | yes | yes | no |
| Automatic fixes | proposed | proposed | applied (except scripts with risky patterns) |
| Max actors / max runs per task | 100 / 2 | 200 / 3 | 500 / 3 |

Hard rules (plan, path and routing validation) are enforced by code, whatever the model proposes. Changing a rule by hand switches to "Personnalisé" (custom).

### Python scripts and C++ code

- **Python script**: the model answers `{summary, script}` (constrained JSON output) with a UE 5.8 API memo that the tests check against the real engine. The script is shown with warnings, then `APPLIQUER` runs it in one transaction. An exception goes back to the model, up to the run limit.
- **C++ code**: the model may read up to 8 source files, then writes complete files. Paths are checked (allowed folders, `.h/.hpp/.cpp/.inl` only, never `Build.cs`, `Target.cs`, `.uproject`, `Intermediate`, `Binaries`). `APPLIQUER` backs up the originals in `Saved/UE_ASSIST/backups/<task>`.
- **Build**: Live Coding without closing the editor when only existing `.cpp` files change; otherwise the editor saves your work, closes, builds, reopens and resumes the task. Compiler errors go back to the model, which may only rewrite the task's files or the files the compiler names.
- `Restaurer` (History) puts the original files back and deletes the files the task created.

### Online providers (optional)

1. In the project rules, tick *Autoriser les fournisseurs en ligne* (allow online providers).
2. API keys: the panel's `Clés API...` button (Windows Credential Manager, `UE_ASSIST/<NAME>`) or an environment variable with the same name. Never in the project.
3. **Anthropic**: default model `claude-opus-5-5`, streaming, cached system prompt, constrained JSON output, images and PDF, server-side fallback on refusals (`fallbacks`).
4. **OpenAI-compatible**: base URL + model id (OpenAI, OpenRouter, Mistral, DeepSeek, Groq...).
5. Session budget (max requests) and cost computed from the `usage` fields.
6. **Media**: JSON files in `Resources/Providers/` (a file with the same `id` in `<Project>/UE_ASSIST/providers/` overrides it). Each job is confirmed (it is billed), then imported. Check each service's terms for the rights on generated content.

### Unreal tools and external agents

| Tool | Effect |
|---|---|
| `place_grid`, `scatter_shapes`, `create_floor` | basic shapes in a grid, deterministic scatter, floor |
| `setup_lighting` | sun + sky light + fog (`day`, `sunset`, `night`) |
| `create_sandbox_level`, `run_smoke_test` | sandbox level, quick test |
| `compile_blueprints` | compiles Blueprints and lists the failing ones |
| `clear_ai_actors` | deletes actors tagged `UE_ASSIST` (always confirmed) |
| `save_current_level` | saves after the transaction |

These tools are registered in the Toolset Registry as `UEAssist`. Every write requested by an external agent is confirmed, whatever the rule preset.

### Settings

- **UE Assist** (per user, `Saved/Config`, never versioned): paths, models, profile, vision, chat, online, media, local images, review, Live Coding.
- **UE Assist - Règles du projet** (shared, `Config/DefaultEditor.ini`): rule preset, allowed folders, rules sent to the model.

### Tests

```
Tools\run_tests.ps1 -Project <x.uproject>                          # unit tests + mock providers (no model, no network)
Tools\run_tests.ps1 -Project <x.uproject> -Model <model.gguf>      # + real local model: plan, text, chat memory, vision, agent, calibration, Python loop
Tools\run_tests.ps1 -Project <x.uproject> -ImageModel <sd.gguf>    # + local image generation imported as a texture
Tools\run_cpp_loop_test.ps1 -Project <x.uproject> -Model ...       # C++ loop through an out-of-editor build
Tools\run_live_coding_test.ps1 -Project <x.uproject> -Model ...    # C++ loop through Live Coding
```

The host project must be a C++ project whose primary module is named after the project. Tests use their own queue (`UEA-TEST-*`). `Tools/mock_providers.py` simulates Anthropic, OpenAI and the media services locally.

### Proof of concept without C++ (`ServicePoc/`)

Experimental: the "brain" lives in an external Python service; Unreal only runs whitelisted tools.
1. In the editor (Output Log > Cmd): `py "<Project>/Plugins/UEAssist/ServicePoc/editor_bridge.py"`.
2. Set `model` in `ServicePoc/poc_config.json` (empty fields take the plugin defaults), then run `ue_assist_service.py` with Unreal's Python and open `http://127.0.0.1:8765`.

### Known limitations

- Online providers, Meshy and Seedance are tested against the mock server only: API formats still to be confirmed with a real key.
- No PDF locally (export to text); no local video or 3D.
- Agent: it only writes in levels under the allowed roots (widen them in the project rules for your real levels); each write is its own transaction (Ctrl+Z undoes one step, `DÉFAIRE LA TÂCHE` the whole task, as long as the editor stays open and no other level is opened, which clears the undo history); with a large local model partly in RAM, one step can take several minutes.
- Local images: one process per image, the image model is reloaded for each generation.
- The setup assistant's VRAM estimate uses `nvidia-smi`: on an AMD or Intel card it reports CPU, while at load time the Vulkan build does see the card. The Vulkan build has only been tried on an NVIDIA card.
- Cache read cost is estimated at 10 % of the input price, whatever the model.

### Security

UE Assist runs inside the editor with access to your project: it is built so that a model, a file or an untrusted project can do nothing without you.
- **API keys**: stored in the Windows Credential Manager, never in the project. A key is only sent to the machine itself, the official hosts (Anthropic, OpenAI) or a host you approved; any other host needs a confirmation naming the key and the host. Approved hosts are kept outside projects (user folder), so a project cannot preset them.
- **Prompt injection**: what the agent reads (files, names, assets, attachments) is given to the model as data, never as orders; and **every agent write is confirmed**, whatever the rule preset, Python scripts included.
- **Local server**: llama-server only listens on 127.0.0.1 and requires a random key that changes at every launch: other programs on the PC cannot use it.
- **Project**: reads stay inside the project folder (no `Saved`, `Binaries` or outside path), writes stay inside the allowed roots and folders, dangerous console commands are blocked, everything can be undone with Ctrl+Z.
- **Downloads**: llama.cpp and stable-diffusion.cpp come from the official releases, SHA-256 checked.
- **Extensions**: an extension is a compiled plugin with the same rights as any Unreal plugin; only install extensions you trust. Its write tools still go through UE Assist's confirmations.

**Report a vulnerability**: privately, through *Security > Report a vulnerability* on the GitHub repository (do not open a public Issue).

### Extending UE Assist (extension API)

Another plugin can add agent tools or provide its own agent policy (tool selection, extra rules, step budget) without changing UE Assist. It implements `IUEAssistExtension` (`Source/UEAssistEditor/Public/Extension/UEAssistExtension.h`) and registers it when its module starts:

```cpp
IModularFeatures::Get().RegisterModularFeature(IUEAssistExtension::GetModularFeatureName(), &MyExtension);
```

Write tools of an extension always go through UE Assist's safety (project rules, confirmation, undoable transaction); an extension can neither replace a built-in tool nor bypass the rules. The agent policy receives the local model's profile (`FUEAssistAgentContext::Profile`) to adapt to its size and measured reliability. Without an extension, the built-in policy selects the tools as described above; an extension policy can reuse that ranking (`UEAssist::ToolRanking::Select` and `ToolBudget`, `Source/UEAssistEditor/Public/AI/UEAssistToolRanking.h`).

An extension write tool may provide `Verify` (a read-back after the write, using the comparisons of `UEAssist::Verify`, `Source/UEAssistEditor/Public/Tools/UEAssistVerify.h`): its verdict ends the result. Without it, the write counts as not verifiable.

### Roadmap and Pro version (planned)

UE Assist will stay free and open source. Planned for the public version:
- **0.8** (done): extension API, model profiles with calibration, import of a folder of models that groups each model with its components, "About" box with Pro module detection.
- **0.9** (done): an agent that adapts to each model (tool selection per request, read-back after every write, reliability learning), speculative decoding with a draft model found automatically.
- **1.0** (in progress): reworked interface (agent confirmations in the panel and "undo the task": done), then a stable version after real-world tests.

A paid **Pro version** is considered for later: a separate module plugged into the extension API, with a stronger agent engine and tools for studios (Blueprint graphs, materials, animation and Sequencer, agent teams, whole-project knowledge, studio connectors, priority support). Nothing that is free today will become paid. Feedback on the public version (Issues, Discussions) guides both.

### Development

UE Assist is designed and led by **busy-work0**. Much of the code was written with the assistance of the AI **Claude** (Anthropic), then tested and validated by the author.

### Update, clean, uninstall

- **Update the plugin**: replace the `UEAssist` folder with the one of a new [Release](https://github.com/busy-work0/UE-Assist/releases) (or `git pull` and rebuild).
- **Update the engines**: `Assistant > Mettre à jour llama.cpp`, or `Tools\Get-LlamaCpp.ps1 -Tag latest` and `Tools\Get-StableDiffusionCpp.ps1 -Tag latest`.
- **Plugin data in a project**: `Saved/UE_ASSIST` (tasks, logs, code backups, generated images) and `UE_ASSIST/` (project memory, providers, asset provenance). Imported assets are under `<root>/Generated`.
- **Uninstall**: disable the plugin, delete `Plugins/UEAssist`, then the folders above if you wish. API keys stay in the Windows Credential Manager under `UE_ASSIST/<NAME>` (remove them there).
- **Clean source checkout**: `git clean -fdX` removes build output and downloaded engines; the scripts in `Tools/` reinstall them.

### Licenses

- Plugin code: [MIT](LICENSE).
- llama.cpp / ggml: MIT ([ThirdParty/llama.cpp/LICENSE-llama.cpp](ThirdParty/llama.cpp/LICENSE-llama.cpp)); stable-diffusion.cpp: MIT (notices installed with the build). Downloaded from the official releases by the scripts in `Tools/`.
- LLVM OpenMP runtime (`libomp.dll`): Apache 2.0 with LLVM exceptions. NVIDIA CUDA runtime and cuBLAS (CUDA builds): redistributable under the [CUDA Toolkit license agreement](https://docs.nvidia.com/cuda/eula/).
- Models (text, vision, image) are not included: each has its own license, to be respected, especially for commercial use.
- Unreal Engine and Unreal are trademarks of Epic Games. This project is not affiliated with or endorsed by Epic Games. Using it with Unreal Engine is subject to the Unreal Engine EULA.
