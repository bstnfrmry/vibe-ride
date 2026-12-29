#!/usr/bin/env python3
"""Asks Claude, the way Mind does through the claude command, what each sentence of game/Tests/Mind/sentences.txt means, and scores the calls.
Runs use the subscription. Answers are kept in game/Saved/Mind, so running again only asks what changed; --fresh asks everything again."""
import argparse, concurrent.futures, hashlib, json, os, pathlib, shutil, statistics, subprocess, tempfile, threading, time

root = pathlib.Path(__file__).resolve().parent.parent
tests = root / "game/Tests/Mind"
short = {"w": "write", "c": "candidates", "+": "add_candidates", "-": "remove_candidates", "e": "erase", "u": "undo", "n": "new_puzzle"}

# Must stay the same as CliSystem in Mind/Wire.cpp; the test VibeRide.Mind.Prompt compares them, through --print-args.
FORMAT = ("\n\nAnswer with JSON only, without a code fence: an array of tool calls in order, [] when there is nothing to call. "
	"Each call is one flat object with exactly the fields of its tool. The tools and their fields:")


def compact(value):
	return json.dumps(value, separators=(",", ":"), ensure_ascii=False)


def fields(tool):
	schema = tool["schema"]
	optional = [name for name in schema["properties"] if name not in schema.get("required", [])]
	return compact({"tool": {"const": tool["name"]}, **schema["properties"]}) + (f" Optional: {', '.join(optional)}." if optional else "")


def system_prompt(game, variant):
	if variant == "schema":
		return game["briefing"] + "\n\nTools:" + "".join(f"\n- {t['name']}: {t['description']}" for t in game["tools"])
	return game["briefing"] + FORMAT + "".join(f"\n- {t['name']}: {t['description']} {fields(t)}" for t in game["tools"])


def actions_schema(game):
	options = []
	for tool in game["tools"]:
		schema = json.loads(compact(tool["schema"]))
		schema["properties"] = {"tool": {"type": "string", "const": tool["name"]}, **schema["properties"]}
		schema["required"] = ["tool"] + schema.get("required", [])
		options.append(schema)
	return {"type": "object", "properties": {"actions": {"type": "array", "items": {"anyOf": options}}}, "required": ["actions"], "additionalProperties": False}


def arguments(game, variant="text", effort="low"):
	args = ["-p", "--model", "claude-haiku-5-5", "--effort", effort, "--tools", "", "--strict-mcp-config", "--setting-sources", "",
		"--disable-slash-commands", "--no-session-persistence", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose",
		"--system-prompt", system_prompt(game, variant)]
	return args + (["--json-schema", compact(actions_schema(game))] if variant == "schema" else [])


def environment(thinking):
	env = {k: v for k, v in os.environ.items() if not k.startswith(("CLAUDE", "ANTHROPIC"))}
	env.update(CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC="1", ENABLE_CLAUDEAI_MCP_SERVERS="false", CLAUDE_CODE_MAX_RETRIES="1")
	if not thinking:
		env["MAX_THINKING_TOKENS"] = "0"
	return env


def framed(said):
	# Bare words read like someone chatting with Claude. As a quoted transcript, far more misheard ones are understood.
	return 'Transcript: "' + said.replace('"', "'") + '"'


def ask(claude, args, env, said, warm):
	with tempfile.TemporaryDirectory() as empty:
		child = subprocess.Popen([claude, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, cwd=empty, env=env, text=True)
		stop = threading.Timer(60, child.kill)
		stop.start()
		time.sleep(warm)
		start = time.time()
		child.stdin.write(json.dumps({"type": "user", "message": {"role": "user", "content": framed(said)}}) + "\n")
		child.stdin.flush()
		result = {}
		for line in child.stdout:
			event = json.loads(line)
			if event.get("type") == "result":
				result = event
				break
		seconds = time.time() - start
		child.stdin.close()
		child.stdout.close()
		child.wait()
		stop.cancel()
	if not result or result.get("is_error"):
		return {"seconds": seconds, "text": None, "error": str(result.get("result"))}
	text = json.dumps(result["structured_output"]["actions"]) if result.get("structured_output") else result.get("result", "")
	return {"seconds": seconds, "text": text, "tokens": result["usage"]["output_tokens"]}


def plain(call):
	call = dict(call)
	name = call.pop("tool")
	if isinstance(name, dict):
		name = name["const"] # Mind accepts this too
	digits = call.get("digits", call.get("digit", []))
	digits = "".join(map(str, sorted(digits if isinstance(digits, list) else [digits])))
	return " ".join(filter(None, [name, str(call.get("cell", "")).upper(), digits, call.get("level", "")]))


def understood(text):
	try:
		return "; ".join(plain(call) for call in json.loads(text))
	except Exception:
		return f"unreadable: {text!r}"


def sentences(file):
	kind = ""
	for line in file.read_text().splitlines()[2:]:
		if line.startswith("#"):
			kind = line[2:]
		elif line.strip():
			said, *wanted = [part.strip() for part in line.split("|")]
			yield kind, said, ["; ".join(" ".join([short[c.split()[0]], *c.split()[1:]]) for c in w.split(";") if c.strip()) for w in wanted]


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--game", default=str(tests / "sudoku.json"), help="briefing and tools")
	parser.add_argument("--sentences", default="sentences.txt", help="another file in game/Tests/Mind, such as french.txt")
	parser.add_argument("--variant", choices=["text", "schema"], default="text")
	parser.add_argument("--effort", default="low")
	parser.add_argument("--no-thinking", action="store_true")
	parser.add_argument("--jobs", type=int, default=6)
	parser.add_argument("--limit", type=int, default=0, help="only every nth sentence, so that this many are asked")
	parser.add_argument("--only", nargs="*", help="only sentences under headings starting with these words")
	parser.add_argument("--warm", type=float, default=2, help="seconds a process is started ahead")
	parser.add_argument("--fresh", action="store_true")
	parser.add_argument("--print-args", action="store_true", help="writes the command that Mind must run too, for its test")
	options = parser.parse_args()

	game = json.loads(pathlib.Path(options.game).read_text())
	args = arguments(game, options.variant, options.effort)
	if options.print_args:
		(tests / "args.json").write_text(json.dumps(args, indent=1, ensure_ascii=False) + "\n")
		return
	claude = shutil.which("claude", path=f"{os.path.expanduser('~/.local/bin')}:/opt/homebrew/bin:/usr/local/bin")
	env = environment(not options.no_thinking)
	kept = root / "game/Saved/Mind"
	kept.mkdir(parents=True, exist_ok=True)
	every = list(sentences(tests / options.sentences))
	if options.only:
		every = [item for item in every if item[0].startswith(tuple(options.only))]
	if options.limit:
		every = every[::max(1, len(every) // options.limit)][:options.limit]

	def one(item):
		key = hashlib.sha256(json.dumps([args, options.no_thinking, framed(item[1])]).encode()).hexdigest()[:24]
		file = kept / f"{key}.json"
		if file.exists() and not options.fresh:
			return json.loads(file.read_text())
		answer = ask(claude, args, env, item[1], options.warm)
		if answer["text"] is not None:
			file.write_text(json.dumps(answer))
		return answer

	with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
		answers = list(pool.map(one, every))
	good, by_kind = 0, {}
	for (kind, said, wanted), answer in zip(every, answers):
		got = understood(answer["text"]) if answer["text"] is not None else f"error: {answer['error']}"
		right = got in wanted
		good += right
		tally = by_kind.setdefault(kind, [0, 0])
		tally[0] += right
		tally[1] += 1
		if not right:
			print(f"  {said!r}: wanted {' | '.join(wanted) or 'nothing'}, got {got or 'nothing'}")
	times = sorted(a["seconds"] for a in answers)
	print(f"{good}/{len(every)} right.", ", ".join(f"{k} {a}/{b}" for k, (a, b) in by_kind.items()))
	print(f"Seconds from sentence to calls: median {statistics.median(times):.2f}, 90% under {times[int(len(times) * .9)]:.2f}, worst {times[-1]:.2f}")


main()
