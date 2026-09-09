#!/usr/bin/env python3
"""Select and extract a practical daily-conversation How2Sign motion pack."""

from __future__ import annotations

import argparse
import csv
import json
import math
import re
import shutil
import sys
import zipfile
from dataclasses import dataclass
from pathlib import Path, PurePosixPath

from pipeline_common import load_cpu_pickle_bytes, reject_output_overlap


REPO_ROOT = Path(__file__).resolve().parents[2]
WORKSPACE_ROOT = REPO_ROOT.parent
SIGNAVATARS_ROOT = WORKSPACE_ROOT / "SignAvatars"


@dataclass(frozen=True)
class Target:
    token: str
    phrase: str
    source_phrase: str | None = None


# Each phrase is an exact normalized match for a locally available How2Sign
# sentence. Tokens describe the intended clip to Gemini and remain short enough
# for the ESP manifest. These are dataset utterances, not generated poses.
TARGETS = (
    Target("HELLO", "Hello!"),
    Target("THANK_YOU", "Thank you."),
    Target("THANKS", "Thanks."),
    Target("HOWS_THAT", "How's that?"),
    Target("HOW_ARE_YOU", "How are you?"),
    Target("HOWS_IT_GOING", "How's it going?"),
    Target("WHATS_UP", "What's up?"),
    Target("WELCOME", "Welcome!"),
    Target("YOURE_WELCOME", "You're very welcome.", "Your very welcome."),
    Target("SORRY", "Sorry.", "Teri: Sorry."),
    Target("WELCOME_BACK", "Welcome back."),
    Target("TAKE_CARE", "Take care."),
    Target("GOOD_LUCK", "Good luck."),
    Target("SEE_YOU_SOON", "See you soon."),
    Target("SEE_YOU_THEN", "See you then."),
    Target("HAVE_A_GOOD_DAY", "Thank you and have a good day."),
    Target("HAVE_FUN", "Have fun with it."),
    Target("HI_EVERYONE", "Hi everyone."),
    Target("HELLO_FOLKS", "Hello folks."),
    Target("HI_GUYS", "Hi guys!"),
    Target("OH_HEY", "Oh, hey!"),
    Target("CHEERS", "Cheers."),
    Target("PEACE", "Peace!"),
    Target("YES", "Yes."),
    Target("OKAY", "Okay?"),
    Target("OF_COURSE", "Of course!"),
    Target("THATS_OKAY", "That's okay."),
    Target("THATS_FINE", "That's fine."),
    Target("THATS_CORRECT", "That's correct."),
    Target("NO_PROBLEM", "That's no problem."),
    Target("ALL_RIGHT", "All right."),
    Target("IM_NOT_SURE", "I'm not sure."),
    Target("NOTHING", "Nothing."),
    Target("PROBABLY", "Probably."),
    Target("WHAT_DO_I_DO", "What do I do?"),
    Target("HOW_DO_I_FIX_THIS", "How do I fix this?"),
    Target("WHAT_DO_YOU_SEE", "What do you see?"),
    Target("HOW_DO_THIS", "How do you do this?"),
    Target("HOW_DO_THAT", "How do you do that?"),
    Target("CAN_YOU_SEE", "Can you see that?"),
    Target("CAN_YOU_HOLD_IT", "Can you hold it?"),
    Target("DO_YOU_SEE", "Do you see that?"),
    Target("LOOK_AT_THAT", "Look at that."),
    Target("LISTEN_TO_THAT", "Listen to that."),
    Target("DID_YOU_KNOW", "Did you know that?"),
    Target("WHAT_DO_THEY_SAY", "What do they say?"),
    Target("DOES_THAT_MAKE_SENSE", "Does that make sense?"),
    Target("ONE_MORE_TIME", "One more time."),
    Target("I_HAD_NO_IDEA", "I had no idea."),
    Target("WHY", "Why?"),
    Target("WHY_IS_THAT", "Why is that?"),
    Target("HOW_LONG_DOES_IT_TAKE", "How long does it take?"),
    Target("ARE_YOU_READY", "Are you ready?"),
    Target("THINK_OF_YOURSELF", "What do you think of yourself?"),
    Target("HOW_DO_YOU_FEEL", "How do you feel about yourself?"),
    Target("ASK_FOR_HELP", "Ask for help."),
    Target("I_CAN_HELP", "Well I can help."),
    Target("I_CAN_FIX_IT", "I can fix it."),
    Target("STAY_WITH_ME", "Stay with me."),
    Target("I_CANT_HEAR", "I can't hear him."),
    Target("I_HAVE_A_QUESTION", "So, I have a question for you."),
    Target("I_HAVE_THE_ANSWER", "I think I have the answer."),
    Target("UNDERSTAND", "They do understand."),
    Target("REPEAT_IT", "You repeat it."),
    Target("SLOW_DOWN", "Slow it down."),
    Target("TRY_THAT_AGAIN", "Try that again."),
    Target("LETS_TRY_AGAIN", "Let's try that again."),
    Target("DO_IT_AGAIN", "Let's do it again."),
    Target("DONT_DO_THAT", "Don't do that."),
    Target("LETS_NOT_DO_THAT", "Let's not do that."),
    Target("DONT_BE_AFRAID", "Don't be afraid."),
    Target("DONT_BE_TENSE", "Don't be tense."),
    Target("BE_CAREFUL", "Be careful."),
    Target("BE_PATIENT", "Be patient."),
    Target("COME_OVER", "Come over."),
    Target("COME_BACK", "Come back."),
    Target("COME_DOWN_HERE", "Come down here."),
    Target("READY", "Ready?"),
    Target("READY_TO_GO", "Ready to go."),
    Target("IM_READY_TO_GO", "I'm ready to go."),
    Target("HERE_WE_GO", "Here we go."),
    Target("LETS_GO", "Let's go."),
    Target("SHALL_WE", "Shall we?"),
    Target("GO_FOR_IT", "Go for it!"),
    Target("OPEN_IT", "Open it."),
    Target("CLOSE_IT", "Close it."),
    Target("RIGHT_HERE", "Right here."),
    Target("RIGHT_THERE", "Right there."),
    Target("LEFT", "And left."),
    Target("RIGHT_AND_LEFT", "My right and my left."),
    Target("WHERE_TAKE_CLASSES", "Where do I take classes?"),
    Target("WHERE_IS_CLOSEST", "Where's the closest one?"),
    Target("WHERE_ARE_WE_GOING", "But where are we going?"),
    Target("MY_NAME_IS", "My name is Brandon."),
    Target("WANT_COFFEE", "Do you want coffee?"),
    Target("WANT_A_CUP", "Do you want a cup?"),
    Target("SHOULD_I_BUY_IT", "Should I buy it?"),
    Target("I_LOVE_IT", "I love it."),
    Target("WANT_TO_TALK", "So, do you want to talk about it?"),
    Target("DINNER_TIME", "It's almost time for dinner."),
    Target("I_WANT_IT_THERE", "I want it right there."),
    Target("YOU_NEED_WATER", "So, you need water."),
    Target("WHATEVER_YOU_WANT", "Whatever you want."),
    Target("ADD_WATER", "Add some water."),
    Target("LIKE_THAT", "Like that."),
    Target("LITTLE_MORE", "Little more."),
    Target("TOO_MUCH", "Too much?"),
    Target("MY_HOME", "This is my home office."),
    Target("TAKE_THEM_HOME", "Take them home."),
    Target("HARD_WORK", "It's hard work."),
    Target("IT_WORKS_GREAT", "And it works great."),
    Target("EVERYONE_IS_HAPPY", "Everyone is happy."),
    Target("WHAT_MAKES_YOU_HAPPY", "What would make you happy?"),
    Target("ARE_YOU_COMFORTABLE", "Are you comfortable?"),
    Target("DONT_WORRY", "So don't worry about it."),
    Target("TAKE_A_REST", "Take a rest."),
    Target("I_FEEL_SORRY", "I feel horribly sorry."),
    Target("SAY_YOURE_SORRY", "How to say you're sorry."),
    Target("THATS_IT", "That's it."),
    Target("BELIEVE_ME", "Believe me."),
    Target("ITS_FINE", "It's fine."),
    Target("SURE", "Sure.", "Joe Parsons: Sure."),
    Target("GOOD_JOB", "Good job!"),
    Target("THAT_IS_ENOUGH", "That should be enough."),
    Target("HERE_YOU_GO", "Here you go."),
    Target("THERE_YOU_GO", "There you go."),
    Target("VERY_NICE", "Very nice."),
    Target("GOOD", "Good."),
    Target("VERY_GOOD", "Very good."),
    Target("PERFECT", "Perfect."),
)


def normalize(text: str) -> str:
    return " ".join(re.findall(r"[a-z0-9]+", text.lower()))


def validity_mean(values: list[float]) -> float:
    if not values or not all(math.isfinite(v) and 0 <= v <= 1 for v in values):
        raise ValueError("Hand validity must contain finite values in 0..1")
    return sum(values) / len(values)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    default_archive = WORKSPACE_ROOT / "how2sign_pkls_default_shape.zip"
    if not default_archive.exists():
        repository_archive = SIGNAVATARS_ROOT / "how2sign_pkls_default_shape.zip"
        if repository_archive.exists():
            default_archive = repository_archive
    parser.add_argument(
        "--archive",
        type=Path,
        default=default_archive,
    )
    parser.add_argument(
        "--metadata-dir",
        type=Path,
        default=SIGNAVATARS_ROOT / "datasets" / "language2motion" / "text",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=REPO_ROOT / "output" / "how2sign_daily_prepared",
    )
    parser.add_argument(
        "--firmware-include",
        type=Path,
        default=REPO_ROOT
        / "esp32s3_amoled"
        / "main"
        / "app"
        / "generated_daily_animation_aliases.inc",
    )
    parser.add_argument(
        "--backend-module",
        type=Path,
        default=REPO_ROOT
        / "backend"
        / "aura_backend"
        / "generated_daily_animation_tokens.py",
    )
    parser.add_argument("--clean", action="store_true")
    return parser.parse_args()


def load_metadata(metadata_dir: Path) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    for path in sorted(metadata_dir.glob("how2sign_realigned_*.csv")):
        split = path.stem.rsplit("_", 1)[-1]
        with path.open("r", encoding="utf-8", newline="") as handle:
            for row in csv.DictReader(handle, delimiter="\t"):
                row["split"] = split
                rows.append(row)
    if not rows:
        raise FileNotFoundError(f"No How2Sign metadata found in {metadata_dir}")
    return rows


def choose_candidate(
    target: Target,
    rows: list[dict[str, str]],
    member_by_name: dict[str, str],
    archive: zipfile.ZipFile,
) -> tuple[dict[str, str], bytes, dict[str, object], float, float]:
    import numpy as np
    wanted = normalize(target.source_phrase or target.phrase)
    candidates = []
    for row in rows:
        member = f"{row['SENTENCE_NAME']}.pkl"
        if member not in member_by_name or normalize(row["SENTENCE"]) != wanted:
            continue
        start, end = float(row["START_REALIGNED"]), float(row["END_REALIGNED"])
        if not math.isfinite(start) or not math.isfinite(end) or start < 0:
            continue
        duration = end - start
        if 0.45 <= duration <= 7.0:
            blob = archive.read(member_by_name[member])
            payload = load_cpu_pickle_bytes(blob)
            if not isinstance(payload, dict) or "smplx" not in payload:
                continue
            shape = tuple(payload["smplx"].shape)
            if len(shape) != 2 or shape[1] != 182 or shape[0] < 2:
                continue
            try:
                left_valid = validity_mean(np.asarray(payload.get("left_valid", [])).ravel().tolist())
                right_valid = validity_mean(np.asarray(payload.get("right_valid", [])).ravel().tolist())
            except ValueError:
                continue
            candidates.append(
                (row, duration, blob, payload, left_valid, right_valid)
            )
    if not candidates:
        raise ValueError(f"No local How2Sign motion matches {target.phrase!r}")

    # Prefer a complete, compact performance. Extremely short alignments often
    # contain only a transition; the desired duration scales with word count.
    desired = min(3.4, 0.75 + 0.28 * len(wanted.split()))
    def candidate_score(item: tuple[object, ...]) -> float:
        duration = float(item[1])
        left_valid = float(item[4])
        right_valid = float(item[5])
        # Hand visibility is more important than a small duration difference.
        # max() keeps legitimate one-handed signs; min() rewards both hands.
        return (
            max(left_valid, right_valid)
            + 0.30 * min(left_valid, right_valid)
            - 0.035 * abs(duration - desired)
        )

    candidates.sort(key=candidate_score, reverse=True)
    selected = candidates[0]
    if max(float(selected[4]), float(selected[5])) < 0.5:
        raise ValueError(
            f"No reliably visible hand for How2Sign phrase {target.phrase!r}"
        )
    return selected[0], selected[2], selected[3], selected[4], selected[5]


def validate_target_tokens() -> None:
    seen: set[str] = set()
    for target in TARGETS:
        if (
            not target.token
            or len(target.token) >= 24
            or not re.fullmatch(r"[A-Z0-9_]+", target.token)
        ):
            raise ValueError(f"ESP-incompatible token: {target.token!r}")
        if target.token in seen:
            raise ValueError(f"Duplicate target token: {target.token}")
        seen.add(target.token)


def render_python_module(selection: list[dict[str, object]]) -> str:
    tokens = "\n".join(f'    "{item["gloss"]}",' for item in selection)
    phrases = "\n".join(
        f'    "{normalize(str(item["label"]))}": "{item["gloss"]}",'
        for item in selection
    )
    return (
        '"""Generated How2Sign daily-conversation animation vocabulary."""\n\n'
        "# Generated by tools/signavatars_pipeline/prepare_how2sign_daily.py.\n"
        "# Keep the associated research dataset terms with these derived assets.\n"
        "DAILY_ANIMATION_TOKENS = (\n"
        f"{tokens}\n"
        ")\n\n"
        "DAILY_PHRASE_TO_ANIMATION = {\n"
        f"{phrases}\n"
        "}\n"
    )


def main() -> None:
    args = parse_args()
    reject_output_overlap(args.output, args.archive, args.metadata_dir)
    validate_target_tokens()
    rows = load_metadata(args.metadata_dir)

    with zipfile.ZipFile(args.archive) as archive:
        member_by_name: dict[str, str] = {}
        for member in archive.namelist():
            if member.endswith(".pkl"):
                name = PurePosixPath(member).name
                if name in member_by_name:
                    raise ValueError(f"Duplicate archive basename: {name}")
                member_by_name[name] = member

        if args.clean and args.output.exists():
            shutil.rmtree(args.output)
        annotations = args.output / "annotations"
        annotations.mkdir(parents=True, exist_ok=True)

        selection: list[dict[str, object]] = []
        source_rows: list[dict[str, object]] = []
        for index, target in enumerate(TARGETS, start=1):
            row, blob, payload, left_valid, right_valid = choose_candidate(
                target, rows, member_by_name, archive
            )
            basename = f"{row['SENTENCE_NAME']}.pkl"
            destination = annotations / basename
            destination.write_bytes(blob)
            shape = tuple(payload["smplx"].shape)
            duration = float(row["END_REALIGNED"]) - float(row["START_REALIGNED"])
            source_fps = shape[0] / duration

            clip = f"D{index:03d}"
            selection.append(
                {
                    "gloss": target.token,
                    "clip": clip,
                    "video_id": row["SENTENCE_NAME"],
                    "label": target.phrase.rstrip(".!?"),
                     "source_fps": source_fps,
                     "source_duration_seconds": duration,
                     "timing_basis": "pose_rows_uniform_over_alignment_duration",
                }
            )
            source_rows.append(
                {
                    "token": target.token,
                    "clip": clip,
                    "phrase": target.phrase,
                    "dataset_sentence": row["SENTENCE"],
                    "sentence_name": row["SENTENCE_NAME"],
                    "video_id": row["VIDEO_ID"],
                    "split": row["split"],
                    "start_seconds": row["START_REALIGNED"],
                    "end_seconds": row["END_REALIGNED"],
                    "source_frames": shape[0],
                      "source_fps": source_fps,
                      "source_duration_seconds": duration,
                     "timing_basis": "pose_rows_uniform_over_alignment_duration",
                    "left_hand_valid": round(left_valid, 3),
                    "right_hand_valid": round(right_valid, 3),
                }
            )
            print(
                f"[{index:03d}/{len(TARGETS):03d}] {target.token:<22} "
                f"{shape[0]:>3} frames, hands={left_valid:.0%}/{right_valid:.0%} "
                f"<- {basename}",
                flush=True,
            )

    selection_path = args.output / "selected_daily_phrases.json"
    selection_path.write_text(
        json.dumps(selection, indent=2, ensure_ascii=True) + "\n", encoding="utf-8"
    )
    with (args.output / "SOURCE_INDEX.csv").open(
        "w", encoding="utf-8", newline=""
    ) as handle:
        writer = csv.DictWriter(handle, fieldnames=list(source_rows[0]))
        writer.writeheader()
        writer.writerows(source_rows)

    args.firmware_include.parent.mkdir(parents=True, exist_ok=True)
    include_lines = [
        "/* Generated by prepare_how2sign_daily.py; research/demo assets. */"
    ]
    for item in selection:
        token = str(item["gloss"]).lower()
        include_lines.append(f'    {{"{token}", "{item["clip"]}"}},')
    args.firmware_include.write_text(
        "\n".join(include_lines) + "\n", encoding="ascii", newline="\n"
    )

    args.backend_module.parent.mkdir(parents=True, exist_ok=True)
    args.backend_module.write_text(
        render_python_module(selection), encoding="ascii", newline="\n"
    )
    print(f"Prepared {len(selection)} distinct How2Sign motions in {args.output}")
    print(f"Selection: {selection_path}")
    print(f"Firmware aliases: {args.firmware_include}")
    print(f"Backend vocabulary: {args.backend_module}")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        raise
