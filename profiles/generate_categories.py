import argparse
import json
import re
from pathlib import Path


def generate(categories_path: Path, profiles_path: Path, output_path: Path) -> None:
    categories = json.loads(categories_path.read_text(encoding="utf-8"))
    profiles = json.loads(profiles_path.read_text(encoding="utf-8"))
    if not isinstance(categories, list):
        raise ValueError("Invalid categories or profiles document")
    profile_entries = profiles.get("profiles") if isinstance(profiles, dict) else profiles
    if not isinstance(profile_entries, list):
        raise ValueError("Invalid profiles list")
    profile_ids = set()
    for profile in profile_entries:
        profile_id = profile.get("id") if isinstance(profile, dict) else None
        if not isinstance(profile_id, str) or not re.fullmatch(r"[a-z0-9_-]{1,15}", profile_id):
            raise ValueError("Invalid profile ID")
        if profile_id in profile_ids:
            raise ValueError(f"Duplicate profile ID: {profile_id}")
        profile_ids.add(profile_id)

    result = []
    seen = set()
    for category in categories:
        if not isinstance(category, dict):
            raise ValueError("Invalid category")
        code = category.get("categoryCode")
        if not isinstance(code, str) or not re.fullmatch(r"[a-z0-9_]+", code):
            raise ValueError(f"Invalid category code: {code!r}")
        if code in seen:
            raise ValueError(f"Duplicate category code: {code}")
        seen.add(code)
        ids = category.get("janusProfiles", [])
        if not isinstance(ids, list) or any(not isinstance(item, str) for item in ids):
            raise ValueError(f"Invalid profile list for category {code}")
        if len(set(ids)) != len(ids):
            raise ValueError(f"Duplicate profile in category {code}")
        for profile_id in ids:
            if profile_id not in profile_ids:
                raise ValueError(f"Unknown profile {profile_id!r} in category {code}")
        result.append({"categoryCode": code, "janusProfiles": ids})

    data = json.dumps(result, ensure_ascii=True, separators=(",", ":"))
    output_path.write_text(
        "#pragma once\n\n"
        "// Generated from profiles/categories.json. Do not edit.\n"
        f"inline constexpr char kCategoryProfilesJson[] = {json.dumps(data)};\n",
        encoding="utf-8",
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Generate the built-in Tuya category profile mapping")
    parser.add_argument("categories", type=Path)
    parser.add_argument("profiles", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    generate(args.categories, args.profiles, args.output)
