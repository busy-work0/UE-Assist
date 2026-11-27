# UE Assist

**[Français](#français) · [English](#english)**

Plugin **Editor** pour Unreal Engine 5.8 : un assistant IA qui pilote l'éditeur depuis un seul panneau, avec un modèle **local** (GGUF via llama.cpp) par défaut et des fournisseurs **en ligne** en option.

An **Editor** plugin for Unreal Engine 5.8: an AI assistant that drives the editor from a single panel, with a **local** model (GGUF through llama.cpp) by default and optional **online** providers.

> Pré-alpha / pre-alpha (0.5.1) · Windows x64 · Unreal Engine 5.8 · [MIT](LICENSE)

---

## Français

### Ce que fait le plugin

- **Local par défaut** : modèles GGUF servis par `llama-server` (llama.cpp), réglés automatiquement selon le PC (couches sur le GPU, contexte, threads). Aucune requête ne quitte la machine tant que le projet ne l'autorise pas.
- **En ligne si tu le choisis** : Anthropic (Claude), tout fournisseur compatible OpenAI (OpenAI, OpenRouter, Mistral, DeepSeek, Groq...), et des services d'image, de vidéo ou de 3D décrits par des fichiers JSON (exemples fournis : Seedance, Meshy).
- **Rien n'est appliqué sans toi** : plans d'actions Unreal, scripts Python et code C++ sont d'abord affichés (diff pour le code), puis appliqués par `APPLIQUER`, dans une transaction annulable (Ctrl+Z) ou avec une copie de sauvegarde.
- **Corrections automatiques bornées** : si un script lève une exception ou si le code ne compile pas, le modèle reçoit l'erreur exacte et corrige, dans une limite fixée par les règles du projet.
- **File de tâches persistante**, mémoire du projet, scores de réussite mesurés par fournisseur.
- **Agents externes** : les outils du plugin sont publiés dans le Toolset Registry d'UE 5.8, donc utilisables par le serveur Unreal MCP et l'AI Assistant d'Epic, avec les mêmes validations.

### Prérequis

- Windows 10/11 x64, Unreal Engine **5.8** (projet Blueprint ou C++).
- Pour compiler depuis les sources seulement : un projet **C++** et Visual Studio 2022 avec les outils C++ pour Unreal.
- Un modèle GGUF (par exemple un modèle 7–9B quantifié en Q4/Q5). Aucun modèle n'est fourni.
- GPU conseillé : NVIDIA (CUDA), ou toute carte compatible Vulkan (AMD, Intel). Sans GPU, le modèle tourne sur le CPU.

### Installation

**Version prête à l'emploi (conseillée)** : télécharger `UEAssist-<version>-UE5.8-Win64.zip` dans les [Releases](https://github.com/busy-work0/UE-Assist/releases), l'extraire dans `<Projet>/Plugins/` (on obtient `<Projet>/Plugins/UEAssist/UEAssist.uplugin`), puis passer à l'étape 4. Déjà compilé, llama.cpp inclus, marche aussi avec un projet Blueprint.

**Depuis les sources** :

1. Cloner le dépôt dans le dossier `Plugins` du projet :
   ```
   cd <Projet>\Plugins
   git clone https://github.com/busy-work0/UE-Assist.git UEAssist
   ```
2. Télécharger llama.cpp (builds officiels [ggml-org/llama.cpp b11146](https://github.com/ggml-org/llama.cpp/releases/tag/b11146), vérifiés par SHA-256) :
   ```
   powershell -ExecutionPolicy Bypass -File UEAssist\Tools\Get-LlamaCpp.ps1
   ```
   Cela installe `ThirdParty/llama.cpp/win64-cuda` (NVIDIA, environ 700 Mo) et `win64-vulkan` (toutes cartes, environ 80 Mo).
   `-Build vulkan` n'installe que Vulkan. Ces fichiers ne sont pas dans le dépôt (trop gros pour Git).
3. Ouvrir le projet : Unreal propose de compiler le plugin. Il active aussi `Python Editor Script Plugin` et `Toolset Registry`.
   Sur une machine avec 16 Go de RAM, limiter UBT à 2 compilations parallèles (`%APPDATA%\Unreal Engine\UnrealBuildTool\BuildConfiguration.xml`).
4. Au premier lancement, **l'assistant de configuration** s'ouvre (aussi via le bouton `Assistant` du panneau) :
   détection du GPU, de la RAM et de llama.cpp ; choix du modèle (avec une estimation « tient dans la VRAM ») ; test optionnel du modèle ;
   choix d'un jeu de règles (**Prudent**, **Standard** ou **Libre**), du dossier où l'IA peut écrire et de l'autorisation des fournisseurs en ligne. Rien n'est téléchargé.
5. Ouvrir **Tools > UE Assist**. Pour essayer les actions Unreal sans risque : bouton `Niveau bac à sable`.

Pour utiliser le plugin dans plusieurs projets sans le recopier, le placer dans `Engine/Plugins/`.

### Le panneau

| Élément | Rôle |
|---|---|
| **Moteur** | `Local`, `En ligne` (bloqué tant que le projet ne l'autorise pas), `Auto (scores)` si activé |
| **Type** | `Texte / Code`, `Actions Unreal`, `Script Python`, `Code C++`, `Image`, `Vidéo`, `Modèle 3D` |
| **Rôle** (local, texte) | `Auto`, `Planificateur`, `Codeur`, `Équipe locale` (plan puis code, même modèle) |
| **Modèle / Profil** | modèle GGUF actif (`Parcourir...` pour un fichier n'importe où) ; profil `Rapide`, `Équilibré` ou `Qualité` |
| `LANCER` / `AJOUTER À LA FILE` | lance la tâche, ou la met en file si une autre tourne |
| `PLAN SEUL` | plan, invariants et tests, sans implémentation |
| `APPLIQUER` / `REJETER` | décision sur la proposition affichée |
| `ANNULER` | arrête la tâche en cours (la file continue) |
| Onglet **Historique** | toutes les tâches : `Voir`, `Retirer`, `Relancer`, `En ligne` (escalade), `Restaurer` (code) ; scores ; rapport des assets IA |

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
- **Code C++** : le modèle peut lire jusqu'à 8 fichiers source, puis écrit des fichiers complets. Les chemins sont vérifiés (dossiers autorisés, `.h/.hpp/.cpp/.inl` uniquement, jamais `Build.cs`, `Target.cs`, `.uproject`, `Intermediate`, `Binaries`). Le panneau montre le diff ; `APPLIQUER` sauvegarde les originaux dans `Saved/UE_ASSIST/backups/<tâche>`.
- **Compilation** : Live Coding sans fermer l'éditeur quand seuls des `.cpp` existants changent ; sinon l'éditeur enregistre ton travail, se ferme, compile (`Resources/Scripts/UEAssist-Rebuild.ps1`), se rouvre et reprend la tâche. Les erreurs du compilateur (MSVC, linker, UHT) repartent au modèle, qui ne peut réécrire que les fichiers de la tâche ou cités par le compilateur.
- `Restaurer` (Historique) remet les fichiers d'origine et supprime ceux créés par la tâche.

### Modèle local : réglage automatique

Un seul `llama-server` (API locale compatible OpenAI), gardé chargé entre les requêtes. Le plugin essaie le build CUDA puis Vulkan et garde le premier qui voit un GPU (sinon le CPU), choisit une carte dédiée avant un GPU intégré, lit l'en-tête GGUF et la VRAM libre, puis calcule :

```
budget      = VRAM libre - marge Unreal - buffers de calcul (350 Mo + 0,03 Mo par token de contexte)
par couche  = taille moyenne d'une couche + cache KV
couches GPU = clamp(floor(budget / par couche), 0, nb_couches)
threads     = coeurs physiques - 2
```

Si le chargement manque de mémoire : contexte ÷ 2, puis cache KV q8_0, puis -25 % de couches, puis CPU. Le modèle est déchargé pendant Play In Editor. Un autre `llama-server.exe` peut être indiqué dans les réglages.

### Fournisseurs en ligne (optionnels)

1. Dans les règles du projet, cocher *Autoriser les fournisseurs en ligne*.
2. Clés API : bouton `Clés API...` du panneau (coffre d'identifiants Windows, `UE_ASSIST/<NOM>`) ou variable d'environnement du même nom. Jamais dans le projet.
3. **Anthropic** : modèle par défaut `claude-opus-5-5`, streaming, prompt système en cache, sorties JSON contraintes, repli serveur en cas de refus (`fallbacks`). URL de base réglable (proxy).
4. **Compatible OpenAI** : URL de base + identifiant de modèle.
5. Budget de session (requêtes max) et coût calculé à partir des champs `usage`.
6. **Médias** : fichiers JSON dans `Resources/Providers/` (un fichier de même `id` dans `<Projet>/UE_ASSIST/providers/` le remplace). Chaque job est confirmé (il est facturé), le résultat est importé sous `<racine>/Generated` (textures, media source, static mesh via Interchange) et tracé dans `UE_ASSIST/ai_assets.json`. Vérifie les conditions d'utilisation de chaque service pour les droits sur les contenus générés.

### Outils Unreal et agents externes

| Outil | Effet |
|---|---|
| `place_grid`, `scatter_shapes`, `create_floor` | formes de base en grille, dispersion déterministe, sol |
| `setup_lighting` | soleil + sky light + brouillard (`day`, `sunset`, `night`) |
| `create_sandbox_level`, `run_smoke_test` | niveau bac à sable, test rapide |
| `compile_blueprints` | compile les Blueprints et liste ceux en erreur |
| `clear_ai_actors` | supprime les acteurs taggés `UE_ASSIST` (toujours confirmé) |
| `save_current_level` | sauvegarde après la transaction |

Ces outils sont enregistrés dans le Toolset Registry sous le nom `UEAssist`. Toute écriture demandée par un agent externe (Unreal MCP, AI Assistant) est confirmée, quel que soit le jeu de règles.

### Réglages

- **UE Assist** (par utilisateur, `Saved/Config`, jamais versionné) : chemins, modèles, profil, en ligne, médias, revue, Live Coding.
- **UE Assist - Règles du projet** (partagé, `Config/DefaultEditor.ini`) : jeu de règles, dossiers autorisés, règles envoyées au modèle.

### Tests

```
Tools\run_tests.ps1 -Project <x.uproject>                         # unitaires + fournisseurs simulés (sans modèle ni réseau)
Tools\run_tests.ps1 -Project <x.uproject> -Model <modèle.gguf>    # + tests avec un vrai modèle local
Tools\run_cpp_loop_test.ps1 -Project <x.uproject> -Model ...      # boucle C++ par compilation hors éditeur
Tools\run_live_coding_test.ps1 -Project <x.uproject> -Model ...   # boucle C++ par Live Coding
```

Le projet hôte doit être un projet C++ dont le module principal porte le nom du projet. Les tests utilisent leur propre file (`UEA-TEST-*`) et ne touchent pas à l'historique du projet. `Tools/mock_providers.py` simule Anthropic, OpenAI et les services de médias en local.

### Preuve de concept sans C++ (`ServicePoc/`)

Piste expérimentale : le « cerveau » dans un service Python externe, Unreal n'exécutant que des outils autorisés.
1. Dans l'éditeur (Output Log > Cmd) : `py "<Projet>/Plugins/UEAssist/ServicePoc/editor_bridge.py"`.
2. Renseigner `model` dans `ServicePoc/poc_config.json` (les champs vides prennent les valeurs par défaut du plugin), puis lancer `ue_assist_service.py` avec le Python d'Unreal et ouvrir `http://127.0.0.1:8765`.

### Limites connues

- Fournisseurs en ligne, Meshy et Seedance testés uniquement contre le serveur simulé : formats d'API à confirmer avec une vraie clé.
- Avec un modèle 9B, les scripts et le code simples passent ; les demandes complexes finissent plus souvent en « décision utilisateur requise » (escalade en ligne en un clic).
- L'estimation de VRAM de l'assistant utilise `nvidia-smi` : sur une carte AMD ou Intel elle annonce le CPU, alors qu'au chargement le build Vulkan voit la carte.
- Le build Vulkan n'a été essayé que sur une carte NVIDIA.
- Le coût des lectures de cache est estimé à 10 % du prix d'entrée, quel que soit le modèle.

### Licences

- Code du plugin : licence [MIT](LICENSE).
- llama.cpp / ggml : MIT ([ThirdParty/llama.cpp/LICENSE-llama.cpp](ThirdParty/llama.cpp/LICENSE-llama.cpp)), téléchargé depuis la release officielle par `Tools/Get-LlamaCpp.ps1`.
- Runtime OpenMP de LLVM (`libomp.dll`) : Apache 2.0 avec exceptions LLVM (`LICENSE-LLVM-OpenMP`, installé avec les builds).
- Runtime CUDA et cuBLAS de NVIDIA (build CUDA uniquement) : redistribuables selon le [contrat de licence du CUDA Toolkit](https://docs.nvidia.com/cuda/eula/), récupérés depuis la release officielle de llama.cpp.
- Unreal Engine et Unreal sont des marques d'Epic Games. Ce projet n'est ni affilié à Epic Games, ni approuvé par Epic Games. Son utilisation avec Unreal Engine est soumise au contrat de licence d'Unreal Engine.

---

## English

### What it does

- **Local by default**: GGUF models served by `llama-server` (llama.cpp), tuned automatically for the PC (GPU layers, context, threads). No request leaves the machine unless the project allows it.
- **Online when you choose it**: Anthropic (Claude), any OpenAI-compatible provider (OpenAI, OpenRouter, Mistral, DeepSeek, Groq...), and image, video or 3D services described in JSON files (examples included: Seedance, Meshy).
- **Nothing is applied without you**: Unreal action plans, Python scripts and C++ code are shown first (a diff for code), then applied with `APPLIQUER`, in one undoable transaction (Ctrl+Z) or with a backup copy.
- **Bounded automatic fixes**: when a script raises or the code does not compile, the model gets the exact error and fixes it, within a limit set by the project rules.
- **Persistent task queue**, project memory, measured success scores per provider.
- **External agents**: the plugin tools are published in the UE 5.8 Toolset Registry, so the Unreal MCP server and Epic's AI Assistant can use them with the same validation.

The editor UI is in French.

### Requirements

- Windows 10/11 x64, Unreal Engine **5.8** (Blueprint or C++ project).
- To build from source only: a **C++** project and Visual Studio 2022 with the C++ tools for Unreal.
- A GGUF model (for example a 7–9B model quantized to Q4/Q5). No model is included.
- Recommended GPU: NVIDIA (CUDA), or any Vulkan card (AMD, Intel). Without a GPU, the model runs on the CPU.

### Installation

**Ready-to-use build (recommended)**: download `UEAssist-<version>-UE5.8-Win64.zip` from the [Releases](https://github.com/busy-work0/UE-Assist/releases), extract it into `<Project>/Plugins/` (you get `<Project>/Plugins/UEAssist/UEAssist.uplugin`), then go to step 4. Precompiled, llama.cpp included, works with Blueprint projects too.

**From source**:

1. Clone the repository into the project's `Plugins` folder:
   ```
   cd <Project>\Plugins
   git clone https://github.com/busy-work0/UE-Assist.git UEAssist
   ```
2. Download llama.cpp (official [ggml-org/llama.cpp b11146](https://github.com/ggml-org/llama.cpp/releases/tag/b11146) builds, checked against their SHA-256):
   ```
   powershell -ExecutionPolicy Bypass -File UEAssist\Tools\Get-LlamaCpp.ps1
   ```
   This installs `ThirdParty/llama.cpp/win64-cuda` (NVIDIA, about 700 MB) and `win64-vulkan` (any GPU, about 80 MB).
   `-Build vulkan` installs Vulkan only. These files are not in the repository (too large for Git).
3. Open the project: Unreal offers to build the plugin. It also enables `Python Editor Script Plugin` and `Toolset Registry`.
   On a 16 GB RAM machine, limit UBT to 2 parallel compile actions (`%APPDATA%\Unreal Engine\UnrealBuildTool\BuildConfiguration.xml`).
4. On first launch, the **setup assistant** opens (also from the panel's `Assistant` button):
   it detects the GPU, RAM and llama.cpp; lets you pick a model (with a "fits in VRAM" estimate); optionally tests it;
   and applies a rule preset (**Prudent**, **Standard** or **Libre**), the folder the AI may write to, and whether online providers are allowed. Nothing is downloaded.
5. Open **Tools > UE Assist**. To try Unreal actions safely: the `Niveau bac à sable` (sandbox level) button.

To use the plugin in several projects without copying it, put it in `Engine/Plugins/`.

### The panel

| Item | Purpose |
|---|---|
| **Moteur** (engine) | `Local`, `En ligne` (online, blocked until the project allows it), `Auto (scores)` when enabled |
| **Type** | text/code, Unreal actions, Python script, C++ code, image, video, 3D model |
| **Rôle** (local, text) | auto, planner, coder, local team (plan then code, same model) |
| **Modèle / Profil** | active GGUF model (`Parcourir...` to browse anywhere); `Rapide` / `Équilibré` / `Qualité` profile |
| `LANCER` / `AJOUTER À LA FILE` | run the task, or queue it when another one is running |
| `PLAN SEUL` | plan, invariants and tests only |
| `APPLIQUER` / `REJETER` | apply or reject the shown proposal |
| `ANNULER` | stop the running task (the queue goes on) |
| **Historique** tab | every task: view, remove, retry, escalate online, restore code files; scores; AI asset report |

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

- **Python script**: the model answers `{summary, script}` (constrained JSON output) with a UE 5.8 API memo that the tests check against the real engine. The script is shown with warnings (subprocess, asset deletion, network...), then `APPLIQUER` runs it in one transaction. An exception goes back to the model, up to the run limit.
- **C++ code**: the model may read up to 8 source files, then writes complete files. Paths are checked (allowed folders, `.h/.hpp/.cpp/.inl` only, never `Build.cs`, `Target.cs`, `.uproject`, `Intermediate`, `Binaries`). The panel shows the diff; `APPLIQUER` backs up the originals in `Saved/UE_ASSIST/backups/<task>`.
- **Build**: Live Coding without closing the editor when only existing `.cpp` files change; otherwise the editor saves your work, closes, builds (`Resources/Scripts/UEAssist-Rebuild.ps1`), reopens and resumes the task. Compiler errors (MSVC, linker, UHT) go back to the model, which may only rewrite the task's files or the files the compiler names.
- `Restaurer` (History) puts the original files back and deletes the files the task created.

### Local model: automatic tuning

One `llama-server` (local OpenAI-compatible API), kept loaded between requests. The plugin tries the CUDA build, then Vulkan, and keeps the first one that sees a GPU (otherwise the CPU); it picks a discrete card before an integrated GPU, reads the GGUF header and the free VRAM, then computes:

```
budget     = free VRAM - Unreal margin - compute buffers (350 MB + 0.03 MB per context token)
per layer  = average layer size + KV cache
GPU layers = clamp(floor(budget / per layer), 0, layer_count)
threads    = physical cores - 2
```

When loading runs out of memory: context ÷ 2, then q8_0 KV cache, then -25 % layers, then CPU. The model is unloaded during Play In Editor. Another `llama-server.exe` can be set in the settings.

### Online providers (optional)

1. In the project rules, tick *Autoriser les fournisseurs en ligne* (allow online providers).
2. API keys: the panel's `Clés API...` button (Windows Credential Manager, `UE_ASSIST/<NAME>`) or an environment variable with the same name. Never in the project.
3. **Anthropic**: default model `claude-opus-5-5`, streaming, cached system prompt, constrained JSON output, server-side fallback on refusals (`fallbacks`). Configurable base URL (proxy).
4. **OpenAI-compatible**: base URL + model id.
5. Session budget (max requests) and cost computed from the `usage` fields.
6. **Media**: JSON files in `Resources/Providers/` (a file with the same `id` in `<Project>/UE_ASSIST/providers/` overrides it). Each job is confirmed (it is billed); the result is imported under `<root>/Generated` (textures, media source, static mesh through Interchange) and recorded in `UE_ASSIST/ai_assets.json`. Check each service's terms for the rights on generated content.

### Unreal tools and external agents

| Tool | Effect |
|---|---|
| `place_grid`, `scatter_shapes`, `create_floor` | basic shapes in a grid, deterministic scatter, floor |
| `setup_lighting` | sun + sky light + fog (`day`, `sunset`, `night`) |
| `create_sandbox_level`, `run_smoke_test` | sandbox level, quick test |
| `compile_blueprints` | compiles Blueprints and lists the failing ones |
| `clear_ai_actors` | deletes actors tagged `UE_ASSIST` (always confirmed) |
| `save_current_level` | saves after the transaction |

These tools are registered in the Toolset Registry as `UEAssist`. Every write requested by an external agent (Unreal MCP, AI Assistant) is confirmed, whatever the rule preset.

### Settings

- **UE Assist** (per user, `Saved/Config`, never versioned): paths, models, profile, online, media, review, Live Coding.
- **UE Assist - Règles du projet** (shared, `Config/DefaultEditor.ini`): rule preset, allowed folders, rules sent to the model.

### Tests

```
Tools\run_tests.ps1 -Project <x.uproject>                         # unit tests + mock providers (no model, no network)
Tools\run_tests.ps1 -Project <x.uproject> -Model <model.gguf>     # + tests with a real local model
Tools\run_cpp_loop_test.ps1 -Project <x.uproject> -Model ...      # C++ loop through an out-of-editor build
Tools\run_live_coding_test.ps1 -Project <x.uproject> -Model ...   # C++ loop through Live Coding
```

The host project must be a C++ project whose primary module is named after the project. Tests use their own queue (`UEA-TEST-*`) and do not touch the project history. `Tools/mock_providers.py` simulates Anthropic, OpenAI and the media services locally.

### Proof of concept without C++ (`ServicePoc/`)

Experimental: the "brain" lives in an external Python service; Unreal only runs whitelisted tools.
1. In the editor (Output Log > Cmd): `py "<Project>/Plugins/UEAssist/ServicePoc/editor_bridge.py"`.
2. Set `model` in `ServicePoc/poc_config.json` (empty fields take the plugin defaults), then run `ue_assist_service.py` with Unreal's Python and open `http://127.0.0.1:8765`.

### Known limitations

- Online providers, Meshy and Seedance are tested against the mock server only: API formats still to be confirmed with a real key.
- With a 9B model, simple scripts and code pass; complex requests more often end in "user decision required" (one-click online escalation).
- The setup assistant's VRAM estimate uses `nvidia-smi`: on an AMD or Intel card it reports CPU, while at load time the Vulkan build does see the card.
- The Vulkan build has only been tried on an NVIDIA card.
- Cache read cost is estimated at 10 % of the input price, whatever the model.

### Licenses

- Plugin code: [MIT](LICENSE).
- llama.cpp / ggml: MIT ([ThirdParty/llama.cpp/LICENSE-llama.cpp](ThirdParty/llama.cpp/LICENSE-llama.cpp)), downloaded from the official release by `Tools/Get-LlamaCpp.ps1`.
- LLVM OpenMP runtime (`libomp.dll`): Apache 2.0 with LLVM exceptions (`LICENSE-LLVM-OpenMP`, installed with the builds).
- NVIDIA CUDA runtime and cuBLAS (CUDA build only): redistributable under the [CUDA Toolkit license agreement](https://docs.nvidia.com/cuda/eula/), fetched from the official llama.cpp release.
- Unreal Engine and Unreal are trademarks of Epic Games. This project is not affiliated with or endorsed by Epic Games. Using it with Unreal Engine is subject to the Unreal Engine EULA.
