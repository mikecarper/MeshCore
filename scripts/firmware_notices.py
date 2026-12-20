"""Resolve release notices without accepting arbitrary manifest paths."""

import re


def shared_notice_name(suffix, digest):
    return f"SHARED-{digest}{suffix}"


def valid_notice_reference(stem, suffix, record):
    digest = record.get("sha256")
    if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest):
        return False
    local = stem.parent / (stem.name + suffix)
    if record.get("file") == local.name:
        return True
    shared = stem.parent / shared_notice_name(suffix, digest)
    return (record.get("file") == shared.name and not shared.is_symlink()
            and not local.exists() and not local.is_symlink())
