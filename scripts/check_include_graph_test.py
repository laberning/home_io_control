#!/usr/bin/env python3
"""Self-tests for scripts/check-include-graph.py.

Stdlib `assert`-style, no pytest -- mirrors scripts/check_docs_links_test.py. Each case builds a
throwaway component directory in a tmpdir and runs the checker's ``check()`` against it.

Run via `python3 scripts/check_include_graph_test.py`; wired into `make include-graph`.
Exits non-zero if any case fails.
"""

from __future__ import annotations

import importlib.util
import sys
import tempfile
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent

_spec = importlib.util.spec_from_file_location("check_include_graph", SCRIPTS / "check-include-graph.py")
cig = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cig)

_failures: list[str] = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        _failures.append(msg)


def run(files: "dict[str, list[str]]") -> "tuple[list[str], list[str], int]":
    """Build a component dir where each file includes the listed quoted headers, then check it."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name, includes in files.items():
            body = "".join(f'#include "{inc}"\n' for inc in includes)
            (root / name).write_text(body, encoding="utf-8")
        return cig.check(root)


def rules(violations: "list[str]") -> "list[str]":
    """The `R<n> <file>` prefix of each violation, for order-independent comparison."""
    return sorted(" ".join(v.split()[:2]).rstrip(":") for v in violations)


# The minimal well-formed hub every case starts from.
BASE = {
    "hub_core.h": ["proto_frame.h"],
    "hub_internal.h": ["hub_core.h", "log_helpers.h"],
    "hub_status.cpp": ["hub_internal.h"],
    "log_helpers.h": ["proto_frame.h", "radio_interface.h"],
    "proto_frame.h": ["proto_sizes.h"],
    "proto_sizes.h": [],
    "radio_interface.h": ["proto_frame.h", "tuning_config.h"],
    "tuning_config.h": [],
    "hub_ports.h": ["proto_frame.h"],
    "platform_entity_base.h": ["hub_ports.h"],
    "platform_cover.cpp": ["platform_entity_base.h", "entity_helpers.h"],
    "entity_helpers.h": ["log_helpers.h"],
}


def test_clean_tree_passes() -> None:
    violations, warnings, count = run(BASE)
    check(violations == [], f"clean tree: unexpected violations {violations}")
    check(count == len(BASE), f"clean tree: counted {count} files, expected {len(BASE)}")


def test_r1_collaborator_and_header_including_hub_internal() -> None:
    violations, _, _ = run({**BASE, "pairing_engine.cpp": ["hub_internal.h"], "helper.h": ["hub_internal.h"]})
    got = rules(violations)
    for want in ("R1 pairing_engine.cpp", "R1 helper.h"):
        check(want in got, f"R1: expected {want!r} in {got}")
    check("R1 hub_status.cpp" not in got, "R1: hub_*.cpp may include hub_internal.h")


def test_r2_transitive_reach_is_caught_with_its_chain() -> None:
    # A collaborator that includes an innocent-looking header which launders the hub.
    violations, _, _ = run({**BASE, "launder.h": ["hub_core.h"], "exchange_engine.cpp": ["launder.h"]})
    r2 = [v for v in violations if v.startswith("R2 exchange_engine.cpp")]
    check(len(r2) == 1, f"R2: expected one hit for exchange_engine.cpp, got {violations}")
    check(bool(r2) and "exchange_engine.cpp -> launder.h -> hub_core.h" in r2[0], f"R2: chain missing in {r2}")


def test_r2_allowlist_admits_listed_files() -> None:
    violations, _, _ = run({**BASE, "tuning_entities.cpp": ["hub_core.h"], "hub_pairing.cpp": ["hub_core.h"]})
    check(violations == [], f"R2 allowlist: unexpected violations {violations}")


def test_r2_management_actions_may_not_reach_the_hub() -> None:
    # The actions reach the hub through the calls it hands them (ManagementActionsHub), never its header.
    violations, _, _ = run({**BASE, "management_actions.cpp": ["hub_core.h"]})
    check(rules(violations) == ["R2 management_actions.cpp"], f"R2: management_actions.cpp must be refused, got {violations}")


def test_r2_entity_file_including_the_hub_directly_is_caught() -> None:
    violations, _, _ = run({**BASE, "platform_light.cpp": ["platform_entity_base.h", "hub_core.h"]})
    r2 = [v for v in violations if v.startswith("R2 platform_light.cpp")]
    check(len(r2) == 1, f"entity direct include: expected one R2 hit, got {violations}")


def test_r2_entity_file_reaching_the_hub_through_the_entity_base_is_caught() -> None:
    violations, _, _ = run({**BASE, "platform_entity_base.h": ["hub_ports.h", "hub_core.h"]})
    got = rules(violations)
    for want in ("R2 platform_entity_base.h", "R2 platform_cover.cpp"):
        check(want in got, f"entity via base: expected {want!r} in {got}")


def test_r2_stale_allowlist_entry_warns_without_failing() -> None:
    violations, warnings, _ = run({**BASE, "tuning_entities.cpp": ["log_helpers.h"]})
    check(violations == [], f"stale allowlist: must not fail, got {violations}")
    check(any("tuning_entities.cpp" in w for w in warnings), f"stale allowlist: no warning in {warnings}")


def test_r3_protocol_file_including_another_layer() -> None:
    violations, _, _ = run({**BASE, "proto_codecs.h": ["proto_frame.h", "radio_interface.h"]})
    check(rules(violations) == ["R3 proto_codecs.h"], f"R3: got {violations}")


def test_r4_radio_file_including_the_hub() -> None:
    violations, _, _ = run({**BASE, "radio_sx1262.cpp": ["radio_interface.h", "log_helpers.h"]})
    check("R4 radio_sx1262.cpp" in rules(violations), f"R4: got {violations}")


def test_r4_radio_extras_are_allowed() -> None:
    violations, _, _ = run({**BASE, "log_frame.h": [], "redaction.h": [],
                            "radio_sx1276.cpp": ["radio_interface.h", "log_frame.h", "redaction.h", "tuning_config.h"]})
    check(violations == [], f"R4 extras: unexpected violations {violations}")


def test_external_and_missing_includes_are_ignored() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "proto_frame.h").write_text(
            '#include "esphome/core/log.h"\n#include <string>\n#include "generated_image.h"\n', encoding="utf-8")
        violations, _, _ = cig.check(root)
    check(violations == [], f"external includes: unexpected violations {violations}")


def test_include_cycle_terminates() -> None:
    violations, _, _ = run({**BASE, "a.h": ["b.h"], "b.h": ["a.h", "hub_core.h"]})
    got = rules(violations)
    check("R2 a.h" in got and "R2 b.h" in got, f"cycle: expected R2 for both headers, got {got}")


def run_text(files: "dict[str, str]") -> "list[str]":
    """Like run(), but each file holds the given text; returns the violations."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name, text in files.items():
            (root / name).write_text(text, encoding="utf-8")
        return cig.check(root)[0]


def test_r5_only_the_native_api_link_reaches_the_api() -> None:
    api_use = '#include "esphome/components/api/custom_api_device.h"\nclass A : public api::CustomAPIDevice {};\n'
    violations = run_text({
        "native_api_link.h": api_use,
        "native_api_link.cpp": api_use,
        "hub_core.h": '#include "esphome/components/api/custom_api_device.h"\n',
        "management_actions.cpp": "void f() { api::global_api_server->is_connected(); }\n",
        "tuning_entities.cpp": "void g() { esphome::api::thing(); }\n",
    })
    got = rules(violations)
    for want in ("R5 hub_core.h", "R5 management_actions.cpp", "R5 tuning_entities.cpp"):
        check(want in got, f"R5: expected {want!r} in {got}")
    check(not any(v.startswith("R5 native_api_link") for v in violations), f"R5: the link is allowed, got {violations}")


def test_r5_ignores_comments_and_other_namespaces() -> None:
    violations = run_text({
        "hub_events.h": "// Reaches Home Assistant through api::CustomAPIDevice, see native_api_link.h\n"
                        "/* api::global_api_server is only used in the link */\nnamespace spi { int x; }\n",
        "proto_frame.h": "int capi_count = 0;  // not api:: either\n",
    })
    check(not any(v.startswith("R5") for v in violations), f"R5 comments: unexpected {violations}")


def test_r2_the_native_api_link_must_not_reach_the_hub() -> None:
    violations, _, _ = run({**BASE, "native_api_link.cpp": ["native_api_link.h"], "native_api_link.h": ["hub_core.h"]})
    check("R2 native_api_link.cpp" in rules(violations), f"R2 link: got {violations}")


def test_r6_wire_file_including_device_knowledge_directly_is_caught() -> None:
    violations, _, _ = run({**BASE, "proto_commands.h": ["device_model.h"], "device_model.h": []})
    r6 = [v for v in violations if v.startswith("R6 proto_commands.h")]
    check(len(r6) == 1, f"R6 direct: expected one hit for proto_commands.h, got {violations}")
    check(bool(r6) and "proto_commands.h -> device_model.h" in r6[0], f"R6 direct: chain missing in {r6}")


def test_r6_wire_file_reaching_device_knowledge_through_a_chain_is_caught() -> None:
    violations, _, _ = run(
        {
            **BASE,
            "proto_codecs.cpp": ["proto_codecs.h"],
            "proto_codecs.h": ["proto_value_codecs.h"],
            "proto_value_codecs.h": ["device_heating.h"],
            "device_heating.h": [],
        }
    )
    r6 = [v for v in violations if v.startswith("R6 proto_codecs.cpp")]
    check(len(r6) == 1, f"R6 chain: expected one hit for proto_codecs.cpp, got {violations}")
    check(
        bool(r6) and "proto_codecs.cpp -> proto_codecs.h -> proto_value_codecs.h -> device_heating.h" in r6[0],
        f"R6 chain: chain missing in {r6}",
    )
    check("R6 proto_codecs.h" in rules(violations), f"R6 chain: the header itself is also a hit, got {violations}")


def test_r6_device_knowledge_may_include_the_wire_protocol() -> None:
    violations, _, _ = run(
        {
            **BASE,
            "device_model.h": ["proto_frame.h", "proto_main_parameters.h", "proto_device_kinds.h"],
            "device_model.cpp": ["device_model.h", "proto_codecs.h"],
            "device_readings.h": ["device_model.h", "device_transfer_tables.h"],
            "device_transfer_tables.h": ["proto_constants.h"],
            "proto_main_parameters.h": ["proto_constants.h", "proto_device_kinds.h"],
            "proto_constants.h": ["proto_sizes.h"],
            "proto_device_kinds.h": [],
            "proto_codecs.h": ["proto_constants.h", "proto_device_kinds.h"],
            "proto_commands.h": ["proto_codecs.h", "proto_main_parameters.h"],
        }
    )
    check(violations == [], f"R6 allowed direction: unexpected violations {violations}")


def test_r7_device_file_including_a_hub_header_is_caught() -> None:
    violations, _, _ = run({**BASE, "device_model.h": ["proto_frame.h", "log_helpers.h"]})
    check("R7 device_model.h" in rules(violations), f"R7 hub include: got {violations}")


def test_r7_device_file_may_include_proto_and_device_headers_only() -> None:
    violations, _, _ = run(
        {**BASE, "device_model.h": ["proto_frame.h", "device_types.h"], "device_types.h": ["proto_sizes.h"]}
    )
    check(not any(v.startswith("R7") for v in violations), f"R7 allowed: unexpected {violations}")


def test_r7_a_new_device_file_is_covered_without_a_list() -> None:
    violations, _, _ = run({**BASE, "device_brand_new.h": ["hub_ports.h"]})
    check("R7 device_brand_new.h" in rules(violations), f"R7 new file: got {violations}")


def test_r6_wire_file_reaching_a_new_device_file_is_caught_without_a_list() -> None:
    violations, _, _ = run({**BASE, "proto_commands.h": ["device_brand_new.h"], "device_brand_new.h": []})
    check("R6 proto_commands.h" in rules(violations), f"R6 new file: got {violations}")


def main() -> int:
    tests = [obj for name, obj in sorted(globals().items()) if name.startswith("test_") and callable(obj)]
    for test in tests:
        test()
    if _failures:
        for failure in _failures:
            print(f"FAIL: {failure}")
        return 1
    print(f"check_include_graph_test: OK ({len(tests)} tests)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
