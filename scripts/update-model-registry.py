#!/usr/bin/env python3
"""Regenerate resources/models/registry.json from the models.dev catalog.

Nubols compiles this trimmed snapshot in as the offline floor for model
context windows and API prices. It keeps only the providers Nubols routes to,
each model's token limits and its USD prices per million tokens. The runtime
refreshes the same data at most daily and trims a downloaded catalog to the
providers listed here.

Usage:
  scripts/update-model-registry.py              # download https://models.dev/api.json
  scripts/update-model-registry.py api.json     # use a catalog you already saved
"""
import datetime
import json
import pathlib
import sys
import urllib.request

SOURCE = "https://models.dev/api.json"
# models.dev provider IDs Nubols looks up; see provider_registry_ids() in
# src/remote/model_registry.cc for how Nubols providers map onto them.
PROVIDERS = [
    "anthropic",
    "openai",
    "opencode-go",
    "azure",
    "google-vertex",
    "google-vertex-anthropic",
    "amazon-bedrock",
]
OUTPUT = pathlib.Path(__file__).resolve().parent.parent / "resources" / "models" / "registry.json"


def limits(model):
    limit = model.get("limit") if isinstance(model, dict) else None
    if not isinstance(limit, dict):
        return None
    out = {}
    for key in ("context", "input", "output"):
        value = limit.get(key)
        if isinstance(value, (int, float)) and not isinstance(value, bool) and 0 < value < 2**31:
            out[key] = int(value)
    return out if "context" in out else None


PRICE_FIELDS = ("input", "output", "cache_read", "cache_write")


def price_set(source):
    if not isinstance(source, dict):
        return None
    out = {}
    for key in PRICE_FIELDS:
        value = source.get(key)
        if isinstance(value, (int, float)) and not isinstance(value, bool) and value >= 0:
            out[key] = value
    return out if "input" in out and "output" in out else None


def cost(model):
    """Base prices plus context tiers ("above" = context size in tokens)."""
    source = model.get("cost") if isinstance(model, dict) else None
    base = price_set(source)
    if not base:
        return None
    tiers = []
    for tier in source.get("tiers") or []:
        size = (tier.get("tier") or {}).get("size") if isinstance(tier, dict) else None
        prices = price_set(tier)
        if (tier.get("tier") or {}).get("type") == "context" and isinstance(size, int) and size > 0 and prices:
            tiers.append({"above": size, **prices})
    if not tiers and (legacy := price_set(source.get("context_over_200k"))):
        tiers.append({"above": 200000, **legacy})
    if tiers:
        base["tiers"] = sorted(tiers, key=lambda tier: tier["above"])
    return base


def main():
    if len(sys.argv) > 1:
        catalog = json.loads(pathlib.Path(sys.argv[1]).read_text())
    else:
        request = urllib.request.Request(SOURCE, headers={"User-Agent": "nubols-registry-update"})
        with urllib.request.urlopen(request, timeout=60) as response:
            catalog = json.load(response)
    providers = {}
    for provider in PROVIDERS:
        models = catalog.get(provider, {}).get("models", {})
        trimmed = {}
        for model_id, model in sorted(models.items()):
            found = limits(model)
            if not found:
                continue
            if prices := cost(model):
                found["cost"] = prices
            trimmed[model_id] = found
        if not trimmed:
            sys.exit(f"models.dev has no models for {provider}; refusing to write an incomplete snapshot")
        providers[provider] = trimmed
    # One model per line keeps snapshot updates reviewable as diffs.
    lines = ["{", f'  "source": {json.dumps(SOURCE)},',
             f'  "updated": {json.dumps(datetime.date.today().isoformat())},', '  "providers": {']
    for index, (provider, models) in enumerate(providers.items()):
        lines.append(f"    {json.dumps(provider)}: {{")
        entries = [f"      {json.dumps(model_id)}: {json.dumps(limit, separators=(', ', ': '))}"
                   for model_id, limit in models.items()]
        lines.append(",\n".join(entries))
        lines.append("    }" + ("," if index + 1 < len(providers) else ""))
    lines += ["  }", "}", ""]
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text("\n".join(lines))
    count = sum(len(models) for models in providers.values())
    print(f"wrote {OUTPUT.relative_to(OUTPUT.parent.parent.parent)}: {count} models from {len(providers)} providers")


if __name__ == "__main__":
    main()
