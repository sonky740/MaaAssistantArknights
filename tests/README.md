# Offline OCR and formation regressions

From any directory, run `python3 /path/to/MaaAssistantArknights/tests/run_offline_regressions.py`. This is the authoritative entry point: it names every required case, fails on missing cases, import errors, failures, unexpected skips, compilation errors, and nonzero subprocess exits. Standard `python3 -m unittest discover` from the repository root also discovers these tests, but does not enforce the required-case manifest and is not the authoritative run. Existing Python tests elsewhere in the repository use unittest `test_*.py`; native CI runs CTest separately.

Requirements: Python 3, Pillow (`python3 -m pip install Pillow`), a C++17 compiler (`CXX` selects it), Boost.Regex headers (`BOOST_INCLUDE_DIR` overrides the macOS MaaDeps vcpkg default), and OpenCV C++ headers and libraries (the probe defaults to macOS MaaDeps; set `MAA_OPENCV_PREFIX` to another prefix). Python OpenCV is not required. See `tools/formation_state_probe.py` for its OpenCV build details. Missing dependencies fail the suite; none is silently skipped. `KR_TASKS_FILE` overrides the KR task JSON for the Sarkaz/JieGarden regression; leave it unset for the normal run.

The only optional case is `test_external_incident_mismatch`, skipped explicitly when `MAA_FORMATION_INCIDENT_IMAGE` is unset or empty. Set it to an external normalized 1280×720 image to test an expected mismatch; a missing, invalid, or non-matching specified image fails. Never copy personal images or real logs into this repository.

These are offline reproductions, not project integration or live game tests. The OCR scripts compile Boost.Regex itself, but manually mirror portions of MAA's equivalence expansion, ordered replacement and required-name matching rather than execute OCRer or the actual recognition pipeline. They cannot establish complete equivalence to project behavior. The formation probe uses OpenCV on synthetic images and selected repository resources, not the complete project matcher, runtime overlays, controller, click/transition, plugin, callback, or retry logic. The trace tests use synthetic lines only. None verifies real OCR, installed resources, or actual in-game behavior.

## Native Korean roguelike replays on macOS arm64

Build the native Debug core with MaaDeps and emulator extras disabled. Supply three external captures in order: a formation overview, the quick-formation panel showing two selected operators, and the Sami reward screen with the leave button. The formation replay uses the two-card panel layout recorded on 2026-11-19. It changes a 3×3 pixel patch in memory to simulate a missed card selection.

```sh
cmake --build build --config Debug --target MaaCore -j 4
sh tests/run_native_roguelike_replays.sh "$overview_png" "$panel_png" "$reward_png"
```

The runner links to the actual matcher and task plugins. A test controller supplies frames and records input without connecting to an emulator. Each case stores its log in the temporary directory printed by the runner. For a separately staged build, set `MAA_CORE_SOURCE` to its matching headers, `MAA_DEBUG_LIB_DIR` to its Debug libraries and `MAA_RESOURCE_DIR` to the directory containing the packaged `resource` folder. The controller probes use `-fno-access-control` only in the test translation units.

To replay a 1280×720 fixed-layout encounter capture, use the binary in the runner's temporary directory. Pass the canonical event name, visible row count, and expected one-based choice. Adding `blocked` forces that choice in the test policy and requires a chain failure with zero clicks. Both modes use a simulated confirmation page.

```sh
mkdir -p "$scratch/capture"
kr="$PWD/resource/global/YoStarKR"
button="$kr/resource/template/Roguelike/Sami/Sami@Roguelike@StageEncounterLeaveConfirm.png"
"$scratch/encounter_selection_replay" "$scratch/capture" "$PWD" "$kr" Sami "$button" "$frame" 鲍勃杂货店 3 2
"$scratch/encounter_selection_replay" "$scratch/capture" "$PWD" "$kr" Sami "$button" "$frame" 鲍勃杂货店 3 3 blocked
button="$kr/resource/template/Roguelike/Mizuki/Mizuki@Roguelike@StageEncounterLeaveConfirm.png"
"$scratch/encounter_selection_replay" "$scratch/capture" "$PWD" "$kr" Mizuki "$button" "$mizuki_for_survival_opening" 为了生存 1 1
```

### Korean Phantom Banquet

Pass three private 1280×720 captures in this order. Use the two choices, the open collection detail, and the Banquet introduction after closing that detail. The controller repeats the introduction to simulate delayed choices and a timeout. It also checks a result marker and a partial row after closing the detail.

```sh
mkdir -p "$scratch/banquet"
kr="$PWD/resource/global/YoStarKR"
button="$kr/resource/template/Roguelike/Phantom/Phantom@Roguelike@StageEncounterLeaveConfirm.png"
"$scratch/encounter_selection_replay" "$scratch/banquet" "$PWD" "$kr" Phantom "$button" \
  "$choices_png" "$collection_detail_png" "$intro_png"
```

### Korean Phantom collection detail recovery

Pass a private 1280×720 capture with the encounter title in its settled position, followed by a capture with the collection detail open. The replay keeps the title and reconstructs the option markers. Use `camp` for `扎营` and `duck-lead` for `鸭爵主演？`.

```sh
mkdir -p "$scratch/detail"
kr="$PWD/resource/global/YoStarKR"
button="$kr/resource/template/Roguelike/Phantom/Phantom@Roguelike@StageEncounterLeaveConfirm.png"
"$scratch/encounter_selection_replay" "$scratch/detail" "$PWD" "$kr" Phantom "$button" \
  "$settled_title_png" "$collection_detail_png" camp
```

### Korean Sami settlement

Pass private captures of the first page, the loading result, the completed result, the expedition record popup, and the Sami start screen. Pass the score and experience text from the completed result. Append `win` for a successful expedition. The replay expects one advance from the first page and no input on the other screens.

```sh
mkdir -p "$scratch/settlement"
"$scratch/sami_settlement_replay" "$scratch/settlement" "$PWD" "$PWD/resource/global/YoStarKR" \
  "$first_png" "$loading_png" "$result_png" "$popup_png" "$home_png" 15 +17
```

### Korean authentication failure

The native fallback replay checks two consecutive authentication failures and the next successful run for each theme. The JieGarden case also moves the dialog into the copper plugin, including the one-second delay between recognizing the exchange button and clicking it. The expected input count on the dialog is zero. The default run builds the dialog from the Korean text template. To substitute a private 1280×720 capture, use the binary in the temporary directory printed by the runner:

```sh
mkdir -p "$scratch/auth"
"$scratch/encounter_fallback_replay" "$scratch/auth" "$PWD" "$PWD/resource/global/YoStarKR" JieGarden "$auth_png"
```

### Post-battle recheck limit

Pass a private capture of the Korean data synchronization notice. The controller starts with the normal post-battle candidates and preserves the 20-observation limit. It checks the real task-chain callbacks when the notice persists, when a recognized victory or authentication screen appears after the limit, and when Phantom reaches its configured start count. Every case expects zero inputs.

```sh
mkdir -p "$scratch/recheck"
"$scratch/encounter_fallback_replay" "$scratch/recheck" "$PWD" "$PWD/resource/global/YoStarKR" \
    Phantom recheck "$sync_png"
```

## Native operator progression replay on macOS arm64

With the same Debug build, run `sh tests/run_oper_progress_level_replay.sh`. The fixture checks plan validation, strict inspection, level-dial movement and skill rank confirmation using a local controller. To exercise both level number regions on a captured level-selection screen, pass its path and the displayed target, for example `sh tests/run_oper_progress_level_replay.sh "$dial_png" 60`. The test loads the Korean resource overlay.

### Unattended KR screen replay

Run `tests/run_unattended_probe_replays.sh Title matched TITLE.png Mizuki blocked AUTH.png RA4 unknown WRONG_MODE.png` with a Debug MaaCore build. Each group selects a probe, expected result and local 16:9 capture. `BattleInput matched PAUSED.png` checks a swipe on the mock controller. The built-in synthetic replay follows the RA-4 navigation and repeat path, rejects an RA-15 detail and checks the Mizuki result and reward transitions. Black frames, a generic back button, abandonment, and early settlement must block input. `PopupClose matched NOTICE.png` verifies the notice-specific marker and close control in a captured popup. It uses the same library and resource path overrides as the native roguelike replays.

Use Korean catalog captures from the same navigation sequence to check the pan, card selection, and the selected card’s entry button. The second card is Mizuki in the selection and entry fixtures. The recruitment replay uses a sniper voucher on the right and expects one click before the operator list appears.

```sh
tests/run_unattended_probe_replays.sh \
    MizukiCatalog pan "$catalog_without_mizuki" MizukiCatalog select "$mizuki_visible" MizukiCatalog enter "$mizuki_selected" \
    MizukiCatalogChanged "$mizuki_visible" "$authentication_dialog" MizukiStartRecruit "$vouchers" "$operator_list"
```

Use the checked-in text atlas for both queue termination and incident evidence. The queue case passes the settlement request to a running task through the public API in ordinary and unattended modes. The mock device accepts only the current round’s opening and final clicks. The next queued task must stay idle.

```sh
tests/run_unattended_probe_replays.sh RA4Queue matched tests/unattended_text.png Evidence matched tests/unattended_text.png
```

For Tales, use a private 16:9 capture of the Korean settlement heading ｢생존 주기 완료｣. A capture during the animation exercises title recognition before the continue prompt appears. For the positive flow fixture, add ｢탭 하여 계속하기｣ to the lower center of that capture. For the negative fixture, put the same prompt in the same position on a plain background. The flow supplies 21 initial unknown frames. It accepts one click when the title and prompt appear together, or stops at 42 frames with zero clicks when only the prompt appears.

```sh
tests/run_unattended_probe_replays.sh TalesRecoveryTitle matched "$title_png" TalesRecoveryFlow matched "$title_and_prompt_png" TalesRecoveryFlow unknown "$prompt_only_png"
```

### Local ADB capture on macOS

Run `tests/run_local_adb_capture_replay.sh RECORDED_SCREEN_PNG` with the arm64 Debug core. A fake transport converts the recorded frame into raw, gzip and PNG responses, including invalid raw data. The timeout case launches the replay executable itself as a silent mock ADB. It verifies selection, pixel equality, fallback and CPU use while waiting.
