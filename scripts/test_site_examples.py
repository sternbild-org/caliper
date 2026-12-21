"""Unit tests for site/build_examples.py and site/templates/examples.html."""

from __future__ import annotations

from contextlib import chdir
import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest
from html.parser import HTMLParser
from pathlib import Path
from unittest.mock import patch

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import registry_demos
import registry_examples
from check_public_output import (
    check_inputs, check_output, file_name, fragments, has_home_path, pull_requests, site_text_error,
)

COMMIT_A = "1111111111111111111111111111111111111111"
COMMIT_B = "2222222222222222222222222222222222222222"
COMMIT_C = "3333333333333333333333333333333333333333"


def _load_build_examples_module():
    script_path = REPO_ROOT / "site" / "build_examples.py"
    spec = importlib.util.spec_from_file_location("site_build_examples", script_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"could not load module spec from {script_path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


build_examples_mod = _load_build_examples_module()


class _LinkAndImageCollector(HTMLParser):
    def __init__(self) -> None:
        super().__init__()
        self.links: list[str] = []
        self.images: list[dict[str, str | None]] = []

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        attr_map = dict(attrs)
        if tag == "a" and "href" in attr_map and attr_map["href"] is not None:
            self.links.append(attr_map["href"])
        elif tag == "img":
            self.images.append(attr_map)


class PublicOutputTest(unittest.TestCase):
    def test_home_paths_in_public_text(self) -> None:
        for root in ("/" + "Users/", "/" + "home/", "D:" + "\\Users\\", "c:" + "/users/"):
            self.assertFalse(has_home_path(root + "you" + root[-1]))
            for account in ("fixture", "you-extra", "you.name", "you2", "you.",
                            "fixture extra", "you-extra two words"):
                value = root + account + root[-1] + "file"
                self.assertTrue(has_home_path(value))
                self.assertTrue(has_home_path(value.replace("\\", "\\\\")))
            # An exact placeholder can precede a relative path. On Windows
            # the same text can also name a profile with spaces.
            for words in ("you extra", "you two words"):
                value = root + words + root[-1] + "file"
                self.assertFalse(has_home_path(value))
                self.assertFalse(has_home_path(value.replace("\\", "\\\\")))

    def test_relative_paths_after_a_placeholder(self) -> None:
        examples = (
            "Clone into /" + "Users/you and open docs/index.md.",
            "Put the file in /" + "home/me and run tools/setup.sh",
            "Copy /" + "Users/you then edit src/app.cpp",
            "C:" + r"\Users\you then edit src\app.cpp",
            "C:/" + "Users/you and open docs/index.md.",
            "See /" + "home/me docs/index.md",
        )
        for text in examples:
            with self.subTest(text=text):
                self.assertFalse(has_home_path(text))
                self.assertTrue(has_home_path(text + " See /" + "home/fixture/file"))

    def test_home_paths_in_link_labels_and_destinations(self) -> None:
        label = "Use [/" + "Users/you]"
        for target in ("docs/index.md", "https://example.org/"):
            with self.subTest(target=target):
                link = f"{label}({target})"
                self.assertFalse(has_home_path(link))
                self.assertTrue(has_home_path(link + " then /" + "home/fixture/file"))
        self.assertTrue(has_home_path("Use [/" + "Users/you-extra](docs/index.md)"))
        self.assertTrue(has_home_path(label + "(/" + "home/fixture/file)"))
        self.assertTrue(has_home_path(label + "(C:" + r"\Users\fixture\file)"))
        self.assertTrue(has_home_path("Use /" + "Users/you](longer/file"))

    def test_prose_after_a_placeholder(self) -> None:
        examples = {
            "macOS": "Replace /" + "Users/you with your folder.",
            "Linux": "see /" + "home/me now",
            "Windows": "C:" + "\\Users\\you then",
            "punctuation": "Use (/" + "Users/you), then /" + "home/me.",
            "adjacent": "See /" + "home/me,/" + "Users/you!",
            "drive": "See /" + "home/me;C:" + "\\Users\\you.",
            "relative": "After /" + "home/me, see docs/guide.",
            "link": "See /" + "home/me and [the guide](https://example.org/).",
        }
        for platform, text in examples.items():
            with self.subTest(platform=platform):
                self.assertFalse(has_home_path(text))

    def test_placeholder_does_not_hide_a_later_home_path(self) -> None:
        prose = "Replace /" + "Users/you with "
        for root in ("/" + "Users/", "/" + "home/", "C:" + "\\Users\\"):
            self.assertFalse(has_home_path(prose + root + "you"))
            self.assertTrue(has_home_path(prose + root + "fixture" + root[-1] + "file"))
            self.assertFalse(has_home_path(root + "you, " + root + "you extra" + root[-1] + "file"))
            self.assertTrue(has_home_path(root + "you, " + root + "fixture extra" + root[-1] + "file"))

    def test_virtual_home_only_in_the_published_wasm_loader(self) -> None:
        loader = Path("build/wiki-site/assets/caliper-replay/wasm/caliper-views.js")
        value = "/" + "home/web_user"
        self.assertFalse(has_home_path(value, loader))
        self.assertTrue(has_home_path(value))
        self.assertTrue(has_home_path(value, loader.with_name("other.js")))
        self.assertTrue(has_home_path(value, Path("site") / loader.name))
        self.assertTrue(has_home_path(value + "2", loader))
        self.assertTrue(has_home_path("/" + "Users/web_user", loader))

    def test_tracked_file_error_names_the_relative_path_and_line(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, chdir(tmp):
            Path("notes").mkdir()
            Path("notes/example file").write_bytes(b"first\r\n\r\n/" + b"home/fixture/file")
            record = b"100644 " + COMMIT_A.encode() + b" 0\tnotes/example file\0"
            with patch.object(subprocess, "check_output", return_value=record), self.assertRaises(SystemExit) as error:
                check_inputs(COMMIT_B.encode() + b"\0subject\n\0")
            self.assertEqual(str(error.exception),
                             '::error::A home path occurs in tracked file "notes/example file", line 3.')

    def test_generated_file_errors_use_the_output_folder_as_the_root(self) -> None:
        for source in ("the built site", "the built docs"):
            with self.subTest(source=source), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / "index.html").write_text("Page", encoding="utf-8")
                (root / "assets").mkdir()
                (root / "assets/data.json").write_bytes(b'[\n  "/' + b'home/fixture/file"\n]')
                with self.assertRaises(SystemExit) as error:
                    check_output(root, ("",), source)
                self.assertEqual(str(error.exception),
                                 f'::error::A home path occurs in {source}, file "assets/data.json", line 2.')

    def test_message_error_names_the_earlier_commit_and_body_line(self) -> None:
        messages = (COMMIT_B.encode() + b"\0clean tip\n\0" +
                    COMMIT_A.encode() + b"\0subject\n\nbody\n/" + b"home/fixture/file\n\0")
        with self.assertRaises(SystemExit) as error:
            check_inputs(messages)
        self.assertEqual(str(error.exception), f"::error::A home path occurs in commit {COMMIT_A}, line 4.")

    def test_untrusted_names_cannot_issue_runner_commands(self) -> None:
        name = Path("notes/line\r\n::notice::%0A##[warning]file")
        self.assertEqual(file_name(name),
                         r'"notes/line\r\n\u003a\u003anotice\u003a\u003a\u00250A\u0023\u0023[warning]file"')
        self.assertEqual(file_name(Path("notes/Users") / "fixture/folder/file"), '"notes/<redacted>/file"')
        self.assertEqual(file_name(Path("notes/id" + "@host/key=value")), '"notes/<redacted>/<redacted>"')

    def test_incomplete_or_invalid_commit_records_fail(self) -> None:
        for data in (b"", b"bad\0body\0", COMMIT_A.encode() + b"\0", COMMIT_A.encode() + b"\0body"):
            with self.assertRaises(ValueError):
                check_inputs(data)

    def test_missing_page_fails_even_if_other_files_exist(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "index.html").write_text("Page", encoding="utf-8")
            with self.assertRaises(ValueError):
                check_output(root, ("", "examples"), "the built site")

    def test_relative_paths_and_variables(self) -> None:
        for text in ("$HOME/file", "sample/home/file", "https://example.org/home/file"):
            self.assertFalse(has_home_path(text))

    def test_merge_group_requires_metadata_for_each_incoming_head(self) -> None:
        # Two queue entries each contribute one merge and one incoming head.
        first, last = "4" * 40, "5" * 40
        commits = {last: [first, COMMIT_C], first: [COMMIT_A, COMMIT_B],
                   COMMIT_B: [COMMIT_A], COMMIT_C: [COMMIT_A]}
        pulls = {sha: [{"head": {"sha": sha}, "merge_commit_sha": None}] for sha in (COMMIT_B, COMMIT_C)}
        with patch.dict(os.environ, BASE_SHA=COMMIT_A, HEAD_SHA=last), \
                patch("check_public_output.associated_pulls", side_effect=lambda sha: pulls.get(sha, [])):
            self.assertEqual(list(pull_requests("merge_group", {}, commits)), pulls[COMMIT_B] + pulls[COMMIT_C])
            del pulls[COMMIT_B]
            with self.assertRaises(ValueError):
                list(pull_requests("merge_group", {}, commits))

    def test_phrase_across_a_scanner_read_keeps_its_line_number(self) -> None:
        # Cross the 100,000-byte read in Gitleaks detect/directory.go.
        phrase = "qxvplorf zqbdryk"
        text = b"\n" + b"x" * (100_000 - len(phrase) // 2) + b" " + phrase.encode()
        lines = [offset + part[:part.index(phrase)].count("\n") + 1
                 for offset, part in fragments(text) if phrase in part]
        self.assertEqual(set(lines), {2})


class SiteExamplesGeneratorTest(unittest.TestCase):
    def _assert_clean_public_text(self, content: str, label: str) -> None:
        self.assertIsNone(site_text_error(content), f"{label} has an unexpected owner or personal details.")

    def test_live_repo_build_and_rendered_fields(self) -> None:
        entries = registry_examples.load_examples(REPO_ROOT)
        circuit_trace = next(entry for entry in entries if entry["slug"] == "circuit-trace")
        stable_diffusion = next(entry for entry in entries if entry["slug"] == "stable-diffusion")

        with tempfile.TemporaryDirectory() as tmpdir:
            out_dir = Path(tmpdir) / "examples"
            out_html = out_dir / "index.html"
            rc = build_examples_mod.main(
                ["--root", str(REPO_ROOT), "--output", str(out_html)]
            )
            self.assertEqual(rc, 0)
            self.assertTrue(out_html.is_file())
            self.assertTrue((out_dir / "media" / "stable-diffusion.jpg").is_file())

            raw_bytes = out_html.read_bytes()
            self.assertNotIn(b"\r\n", raw_bytes)
            rendered = raw_bytes.decode("utf-8")

        self.assertNotIn(build_examples_mod.CARDS_PLACEHOLDER, rendered)
        self.assertIn("<h1>Examples</h1>", rendered)
        self.assertIn('id="example-mnist"', rendered)
        self.assertIn('src="../assets/mnist-instrument.jpg"', rendered)
        self.assertIn('<span class="card-badge">Built in</span>', rendered)
        self.assertIn("Bundled with Caliper App in examples/mnist", rendered)
        self.assertIn("Circuit Trace", rendered)
        self.assertIn("Stable Diffusion", rendered)
        self.assertLess(rendered.index('id="example-mnist"'), rendered.index('id="example-circuit-trace"'))
        self.assertLess(
            rendered.index('id="example-circuit-trace"'),
            rendered.index('id="example-stable-diffusion"'),
        )
        self.assertIn(circuit_trace["question"], rendered)
        self.assertIn(circuit_trace["summary"], rendered)
        for req in circuit_trace["requirements"]:
            self.assertIn(req, rendered)
        self.assertIn(stable_diffusion["question"], rendered)
        self.assertIn(stable_diffusion["summary"], rendered)
        for req in stable_diffusion["requirements"]:
            self.assertIn(req, rendered)

        self.assertIn('src="../assets/examples/circuit-trace.jpg"', rendered)
        self.assertIn('src="media/stable-diffusion.jpg"', rendered)
        self.assertIn('href="../docs/examples/circuit-trace/"', rendered)
        self.assertIn('href="../docs/examples/stable-diffusion/"', rendered)
        self.assertIn('href="../docs/examples/mnist/"', rendered)
        self.assertIn(
            'href="https://github.com/sternbild-org/caliper-circuit-trace/tree/'
            '58fd56a64525b9ad1090a434e7dd3aea162b885a"',
            rendered,
        )
        self.assertIn(
            'href="https://github.com/sternbild-org/caliper-stable-diffusion/tree/'
            '5d9c1b976618e7c845c1b0a914e14e62df01f8c1"',
            rendered,
        )
        self.assertIn("https://sternbild-org.github.io/organization/assets/fonts/SternbildDisplay-Regular.woff2", rendered)
        self.assertIn("../assets/fonts/IBMPlexSansCondensed-Regular.ttf", rendered)
        self.assertIn("../assets/fonts/SourceCodePro-Regular.ttf", rendered)

        collector = _LinkAndImageCollector()
        collector.feed(rendered)
        self.assertIn("../", collector.links)
        self.assertIn("./", collector.links)
        self.assertIn("../docs/examples/circuit-trace/", collector.links)
        self.assertIn("../docs/examples/mnist/", collector.links)

    def test_public_links_and_contact_details_in_template_and_output(self) -> None:
        template_path = REPO_ROOT / "site" / "templates" / "examples.html"
        template_text = template_path.read_text(encoding="utf-8")
        self._assert_clean_public_text(template_text, "site/templates/examples.html")
        self.assertIn(
            "https://sternbild-org.github.io/organization/assets/caliper-icon-minerals.svg",
            template_text,
        )
        self.assertIn(
            "https://sternbild-org.github.io/organization/assets/caliper-icon-minerals-web.svg",
            template_text,
        )
        self.assertIn(
            "https://sternbild-org.github.io/caliper/assets/og.png",
            template_text,
        )

        with tempfile.TemporaryDirectory() as tmpdir:
            out_html = Path(tmpdir) / "examples" / "index.html"
            build_examples_mod.build_examples(root=REPO_ROOT, output=out_html)
            rendered = out_html.read_text(encoding="utf-8")

        self._assert_clean_public_text(rendered, "generated site/examples/index.html")

    def test_only_project_links_pass_the_site_owner_check(self) -> None:
        for host in ("github.com/{}", "{}.github.io"):
            link = '<a href="https://' + host + '/caliper/">Link</a>'
            self.assertIsNone(site_text_error(link.format("sternbild-org")))
            for other in ("example", "sternbild-org-extra", "other-sternbild-org"):
                self.assertIsNotNone(site_text_error(link.format(other)))

    def test_multi_entry_html_escaping_retired_skip_and_non_site_poster_copy(self) -> None:
        toml_text = f"""\
schema_version = 1

[entries.alpha_probe]
id = "ai.caliperapp.alpha-probe"
title = 'Alpha <Probe> & "Quotes"'
question = 'Does <script>alert("x")</script> stay escaped & safe?'
summary = "Summary with <b>tags</b> & 'quotes'."
repository = "https://github.com/example/alpha-probe"
commit = "{COMMIT_A}"
caliper_min = "0.4.0"
requirements = [
    'GPU with > 16 GB & < 64 GB RAM',
    'Flag "--mode=strict" required',
]
run_steps = [
    {{ summary = "Run alpha.", command = "alpha --run" }},
]
media = {{ poster = "site/assets/examples/alpha.png" }}

[entries.beta_viewer]
id = "ai.caliperapp.beta-viewer"
title = "Beta Viewer"
question = "How do attention heads shift across layers?"
summary = "Second active example with poster outside site/."
repository = "https://github.com/example/beta-viewer"
commit = "{COMMIT_B}"
caliper_min = "0.4.0"
requirements = ["Python 3.12", "Metal or Vulkan GPU"]
run_steps = [
    {{ summary = "Run beta.", command = "beta --run" }},
]
media = {{ poster = "docs/assets/beta-poster.jpg" }}

[entries.old_demo]
id = "ai.caliperapp.old-demo"
title = "Retired Demo"
question = "Should retired entries stay hidden?"
summary = "Retired example."
repository = "https://github.com/example/old-demo"
commit = "{COMMIT_C}"
caliper_min = "0.2.0"
status = "retired"
replaced_by = "alpha_probe"
requirements = ["Python 3.12"]
run_steps = [
    {{ summary = "Run old demo.", command = "old-demo" }},
]
media = {{ poster = "site/assets/examples/old.jpg" }}
"""
        poster_a_bytes = b"\x89PNG\r\n\x1a\nALPHA"
        poster_b_bytes = b"\xff\xd8\xff\xe0BETA\xff\xd9"
        poster_old_bytes = b"\xff\xd8\xff\xd9OLD"

        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir) / "repo"
            (root / "registry").mkdir(parents=True)
            (root / "site" / "assets" / "examples").mkdir(parents=True)
            (root / "docs" / "assets").mkdir(parents=True)

            (root / "registry" / "examples.toml").write_text(
                toml_text, encoding="utf-8", newline="\n"
            )
            (root / "site" / "assets" / "examples" / "alpha.png").write_bytes(poster_a_bytes)
            (root / "docs" / "assets" / "beta-poster.jpg").write_bytes(poster_b_bytes)
            (root / "site" / "assets" / "examples" / "old.jpg").write_bytes(poster_old_bytes)

            out_html = build_examples_mod.build_examples(root=root)
            self.assertEqual(out_html, root / "site" / "examples" / "index.html")
            rendered = out_html.read_text(encoding="utf-8")

            copied_media = out_html.parent / "media" / "beta-viewer.jpg"
            self.assertTrue(copied_media.is_file())
            self.assertEqual(copied_media.read_bytes(), poster_b_bytes)

        self.assertIn("Alpha &lt;Probe&gt; &amp; &quot;Quotes&quot;", rendered)
        self.assertIn(
            "Does &lt;script&gt;alert(&quot;x&quot;)&lt;/script&gt; stay escaped &amp; safe?",
            rendered,
        )
        self.assertNotIn("<script>", rendered)
        self.assertIn("Summary with &lt;b&gt;tags&lt;/b&gt; &amp; &#x27;quotes&#x27;.", rendered)
        self.assertIn("GPU with &gt; 16 GB &amp; &lt; 64 GB RAM", rendered)
        self.assertIn("Flag &quot;--mode=strict&quot; required", rendered)

        self.assertIn('src="../assets/examples/alpha.png"', rendered)
        self.assertIn('src="media/beta-viewer.jpg"', rendered)
        self.assertIn('href="../docs/examples/alpha-probe/"', rendered)
        self.assertIn('href="../docs/examples/beta-viewer/"', rendered)
        self.assertIn(f'href="https://github.com/example/alpha-probe/tree/{COMMIT_A}"', rendered)
        self.assertIn(f'href="https://github.com/example/beta-viewer/tree/{COMMIT_B}"', rendered)
        self.assertNotIn("Retired Demo", rendered)
        self.assertNotIn("old-demo", rendered)

        collector = _LinkAndImageCollector()
        collector.feed(rendered)
        poster_imgs = [
            img for img in collector.images if img.get("src") in ("../assets/examples/alpha.png", "media/beta-viewer.jpg")
        ]
        self.assertEqual(len(poster_imgs), 2)
        self.assertEqual(poster_imgs[0].get("loading"), "eager")
        self.assertEqual(poster_imgs[1].get("loading"), "lazy")

    def test_missing_placeholder_raises_value_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir, self.assertRaises(ValueError):
            build_examples_mod.render_examples_page(
                "<html><body>No placeholder here</body></html>",
                [],
                root=REPO_ROOT,
                output_dir=Path(tmpdir),
            )

    def test_load_builtin_demos_and_render_builtin_card(self) -> None:
        live_demos = build_examples_mod.load_builtin_demos(REPO_ROOT)
        self.assertEqual([demo["id"] for demo in live_demos], ["mnist"])
        self.assertEqual(live_demos[0]["site_poster"], "site/assets/mnist-instrument.jpg")

        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir) / "repo"
            self.assertEqual(build_examples_mod.load_builtin_demos(root), [])

            (root / "registry").mkdir(parents=True)
            (root / "registry" / "demos.toml").write_text(
                f"""\
schema_version = 1

[entries.digits]
id = "digits"
title = 'Digits & "Live"'
kind = "built in"
summary = "Summary with <tags> & 'quotes'."
menu_summary = "Digit training"
source = "Synthetic test."
status = "active"
bundled_path = "examples/digits"
site_poster = "site/assets/digits.jpg"
license = "Apache-2.0"
python_features = ["examples", "torch"]
downloads = [
  {{ id = "data", title = "Digits Dataset", kind = "file", source_repo = "example/digits", approximate_bytes = 66568192, estimate = false, size_source = "Measured.", license = "MIT", gated = false }},
  {{ id = "weights", title = "Weights Pack", kind = "file", source_repo = "example/weights", approximate_bytes = 1500000000, estimate = true, size_source = "Measured.", license = "Apache-2.0", gated = false }},
]

[entries.no_poster]
id = "no-poster"
title = "No Poster"
kind = "built in"
summary = "Built-in demo without site_poster."
source = "Synthetic test."
status = "active"
bundled_path = "examples/no-poster"
license = "Apache-2.0"
python_features = []
downloads = []

[entries.retired_builtin]
id = "old-digits"
title = "Old Digits"
kind = "built in"
summary = "Retired built-in demo."
source = "Synthetic test."
status = "retired"
replaced_by = "digits"
bundled_path = "examples/old-digits"
site_poster = "site/assets/old.jpg"
license = "Apache-2.0"
python_features = []
downloads = []

[entries.ext_demo]
id = "ext-demo"
title = "External Demo"
kind = "external"
summary = "External demo."
source = "Synthetic test."
status = "active"
repository = "https://github.com/example/ext-demo"
commit = "{COMMIT_A}"
caliper_min = "0.6.0"
python_version = "3.12"
install_args = ["-e", "."]
license = "Apache-2.0"
python_features = []
downloads = []
""",
                encoding="utf-8",
                newline="\n",
            )
            loaded = build_examples_mod.load_builtin_demos(root)
            self.assertEqual([demo["id"] for demo in loaded], ["digits"])

            card_first = build_examples_mod.render_builtin_card(loaded[0], index=1)
            self.assertIn('<article class="example-card" id="example-digits">', card_first)
            self.assertIn('<span class="card-index">01</span>', card_first)
            self.assertIn('<span class="card-badge">Built in</span>', card_first)
            self.assertIn('src="../assets/digits.jpg"', card_first)
            self.assertIn('loading="eager"', card_first)
            self.assertIn("Digits &amp; &quot;Live&quot;", card_first)
            self.assertIn("Summary with &lt;tags&gt; &amp; &#x27;quotes&#x27;.", card_first)
            self.assertIn("Bundled with Caliper App in examples/digits", card_first)
            self.assertIn("Caliper Py feature: examples", card_first)
            self.assertIn("Caliper Py feature: torch", card_first)
            self.assertIn("Download: Digits Dataset, about 67 MB (MIT)", card_first)
            self.assertIn("Download: Weights Pack, about 1.5 GB (Apache-2.0)", card_first)

            card_second = build_examples_mod.render_builtin_card(loaded[0], index=2)
            self.assertIn('<span class="card-index">02</span>', card_second)
            self.assertIn('loading="lazy"', card_second)

    def test_mnist_class_separation_uses_configured_poster(self) -> None:
        demos = build_examples_mod.load_builtin_demos(REPO_ROOT)
        demo = next(demo for demo in demos if demo["id"] == "mnist")
        renamed_poster = "site/assets/examples/class-separation-renamed.jpg"
        card = build_examples_mod.render_builtin_card({**demo, "site_poster": renamed_poster}, index=1)

        collector = _LinkAndImageCollector()
        collector.feed(card)
        self.assertEqual(len(collector.images), 5)
        self.assertEqual(collector.images[0]["src"], "../assets/examples/class-separation-renamed.jpg")
        self.assertTrue((collector.images[0]["alt"] or "").startswith("Class Separation"))
        self.assertNotIn("../assets/mnist-instrument.jpg", [image["src"] for image in collector.images])

    def test_demos_site_poster_validation(self) -> None:
        base_builtin = {
            "id": "digits",
            "title": "Digits",
            "kind": "built in",
            "summary": "Built-in demo.",
            "source": "Synthetic test.",
            "status": "active",
            "bundled_path": "examples/digits",
            "site_poster": "site/assets/digits.jpg",
            "license": "Apache-2.0",
            "python_features": [],
            "downloads": [],
        }

        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir) / "repo"
            (root / "examples" / "digits").mkdir(parents=True)
            (root / "site" / "assets").mkdir(parents=True)
            (root / "site" / "assets" / "digits.jpg").write_bytes(b"\xff\xd8\xff\xd9")

            registry_demos.validate_demos(
                {"schema_version": 1, "entries": {"digits": dict(base_builtin)}},
                root=root,
            )

            # Missing poster file on disk fails path check.
            (root / "site" / "assets" / "digits.jpg").unlink()
            with self.assertRaisesRegex(ValueError, "site_poster file does not exist"):
                registry_demos.validate_demos(
                    {"schema_version": 1, "entries": {"digits": dict(base_builtin)}},
                    root=root,
                )

        # Paths outside site/assets/ or invalid POSIX paths fail schema validation.
        for bad_poster in (
            "docs/assets/digits.jpg",
            "site/assets/../digits.jpg",
            "/site/assets/digits.jpg",
            "site\\assets\\digits.jpg",
            "",
        ):
            with self.subTest(site_poster=bad_poster):
                entry = dict(base_builtin)
                entry["site_poster"] = bad_poster
                with self.assertRaisesRegex(ValueError, "site_poster"):
                    registry_demos.validate_demos({"schema_version": 1, "entries": {"digits": entry}})

        # External demos must not set site_poster.
        ext_entry = {
            "id": "ext-demo",
            "title": "External Demo",
            "kind": "external",
            "summary": "External demo.",
            "source": "Synthetic test.",
            "status": "active",
            "repository": "https://github.com/example/ext-demo",
            "commit": COMMIT_A,
            "caliper_min": "0.6.0",
            "python_version": "3.12",
            "install_args": ["-e", "."],
            "license": "Apache-2.0",
            "python_features": [],
            "downloads": [],
            "site_poster": "site/assets/ext.jpg",
        }
        with self.assertRaisesRegex(ValueError, "must not specify site_poster"):
            registry_demos.validate_demos({"schema_version": 1, "entries": {"ext_demo": ext_entry}})

    def test_cli_entrypoint_runs_cleanly(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            out_html = Path(tmpdir) / "out" / "index.html"
            proc = subprocess.run(
                [
                    sys.executable,
                    str(REPO_ROOT / "site" / "build_examples.py"),
                    "--root",
                    str(REPO_ROOT),
                    "--output",
                    str(out_html),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, msg=proc.stderr)
            self.assertTrue(out_html.is_file())
            self.assertIn("Circuit Trace", out_html.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
