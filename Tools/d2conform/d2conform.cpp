// ============================================================================
//  d2conform - Diablo II emulation-based conformance harness
//
//  Replays golden vectors minted from the original PD2-S12 binaries (via Ghidra
//  emulate_function) against OpenD2's ports and asserts they match bit-for-bit.
//  Runs OFFLINE; Ghidra is only needed to mint/expand vectors, not to test.
//
//  It links the SHIPPING port code (Shared/D2Seed.hpp) rather than a copy, so a
//  pass proves the real game logic conforms. Exit 0 = all pass; non-zero = a
//  port diverges from the original (the port is wrong -- do not weaken vectors).
//
//  Usage:
//    d2conform                 run every built-in vector file
//    d2conform <file.json> ... run only the named vector file(s)
// ============================================================================

#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <fstream>
#include <sstream>

#include "D2Seed.hpp"     // the port under test (Shared/)
#include "D2Combat.hpp"   // to-hit port under test (Shared/)

#ifndef D2CONFORM_VECTOR_DIR
#define D2CONFORM_VECTOR_DIR "vectors"
#endif

// ---------------------------------------------------------------------------
// Tiny JSON reader (objects, arrays, strings, integers, bool, null).
// Sufficient for the machine-generated vector files; not a general parser.
// ---------------------------------------------------------------------------
struct JVal
{
	enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
	bool          b = false;
	long long     num = 0;
	std::string   str;
	std::vector<JVal>          arr;
	std::map<std::string,JVal> obj;

	const JVal* find(const char* k) const
	{
		auto it = obj.find(k);
		return it == obj.end() ? nullptr : &it->second;
	}
	long long n(const char* k, long long dflt = 0) const
	{
		const JVal* v = find(k);
		return v ? v->num : dflt;
	}
	bool has(const char* k) const { return find(k) != nullptr; }
};

struct JParser
{
	const char* p;
	const char* end;
	bool ok = true;

	explicit JParser(const std::string& s) : p(s.c_str()), end(s.c_str() + s.size()) {}

	void ws() { while (p < end && (*p==' '||*p=='\t'||*p=='\n'||*p=='\r')) ++p; }

	JVal parse() { ws(); return value(); }

	JVal value()
	{
		ws();
		if (p >= end) { ok = false; return {}; }
		char c = *p;
		if (c == '{') return object();
		if (c == '[') return array();
		if (c == '"') { JVal v; v.type = JVal::STR; v.str = str(); return v; }
		if (c == 't' || c == 'f') return boolean();
		if (c == 'n') { p += 4; JVal v; v.type = JVal::NUL; return v; }
		return number();
	}

	JVal object()
	{
		JVal v; v.type = JVal::OBJ; ++p; ws();
		if (p < end && *p == '}') { ++p; return v; }
		while (p < end)
		{
			ws();
			std::string key = str(); ws();
			if (p < end && *p == ':') ++p;
			v.obj[key] = value(); ws();
			if (p < end && *p == ',') { ++p; continue; }
			if (p < end && *p == '}') { ++p; break; }
			break;
		}
		return v;
	}

	JVal array()
	{
		JVal v; v.type = JVal::ARR; ++p; ws();
		if (p < end && *p == ']') { ++p; return v; }
		while (p < end)
		{
			v.arr.push_back(value()); ws();
			if (p < end && *p == ',') { ++p; continue; }
			if (p < end && *p == ']') { ++p; break; }
			break;
		}
		return v;
	}

	std::string str()
	{
		std::string s;
		if (p < end && *p == '"') ++p;
		while (p < end && *p != '"')
		{
			if (*p == '\\' && p + 1 < end) { ++p; s.push_back(*p++); }
			else s.push_back(*p++);
		}
		if (p < end && *p == '"') ++p;
		return s;
	}

	JVal boolean()
	{
		JVal v; v.type = JVal::BOOL;
		if (*p == 't') { v.b = true;  p += 4; }
		else           { v.b = false; p += 5; }
		return v;
	}

	JVal number()
	{
		JVal v; v.type = JVal::NUM;
		const char* s = p;
		while (p < end && (*p=='-'||*p=='+'||(*p>='0'&&*p<='9')||*p=='.'||*p=='e'||*p=='E')) ++p;
		std::string tok(s, p);
		v.num = (long long)strtoll(tok.c_str(), nullptr, 10);
		return v;
	}
};

// ---------------------------------------------------------------------------
// Dispatch a single case to the port and compare against the golden output.
// Returns true on match; on mismatch prints a diff and returns false.
// ---------------------------------------------------------------------------
static bool run_case(const JVal& c, int idx, const std::string& file)
{
	const JVal* fnv  = c.find("fn");
	const JVal* in   = c.find("in");
	const JVal* out  = c.find("out");
	if (!fnv || !in || !out) { printf("  FAIL %s[%d]: malformed case\n", file.c_str(), idx); return false; }
	const std::string& fn = fnv->str;

	if (fn == "D2Seed_Random")
	{
		uint32_t lo  = (uint32_t)in->n("seedLo");
		uint32_t hi  = (uint32_t)in->n("seedHi");
		uint32_t max = (uint32_t)in->n("max");
		uint32_t got = D2Lib::D2Seed_Random(lo, hi, max);
		uint32_t exp = (uint32_t)out->n("ret");
		bool pass = (got == exp);
		if (out->has("newHi"))
		{
			uint32_t expHi = (uint32_t)out->n("newHi");
			if (hi != expHi)
			{
				pass = false;
				printf("  FAIL %s[%d] %s(seed=%08x:%08x,max=0x%x): newHi expected 0x%08x got 0x%08x\n",
					file.c_str(), idx, fn.c_str(), hi, lo, max, expHi, hi);
			}
		}
		if (!pass && got != exp)
			printf("  FAIL %s[%d] %s(seedLo=0x%08x,seedHi=0x%08x,max=0x%x): expected 0x%x got 0x%x\n",
				file.c_str(), idx, fn.c_str(), (uint32_t)in->n("seedLo"), (uint32_t)in->n("seedHi"), max, exp, got);
		return pass;
	}
	else if (fn == "D2_ToHitPercent")
	{
		int AR   = (int)in->n("AR");
		int DEF  = (int)in->n("DEF");
		int aLvl = (int)in->n("aLvl");
		int dLvl = (int)in->n("dLvl");
		int got  = D2Lib::D2_ToHitPercent(AR, DEF, aLvl, dLvl);
		int exp  = (int)out->n("chance");
		if (got != exp)
		{
			printf("  FAIL %s[%d] %s(AR=%d,DEF=%d,aLvl=%d,dLvl=%d): expected %d got %d\n",
				file.c_str(), idx, fn.c_str(), AR, DEF, aLvl, dLvl, exp, got);
			return false;
		}
		return true;
	}
	else if (fn == "D2Seed_RandomInRange")
	{
		uint32_t lo   = (uint32_t)in->n("seedLo");
		uint32_t hi   = (uint32_t)in->n("seedHi");
		int32_t  mn   = (int32_t)in->n("min");
		int32_t  mx   = (int32_t)in->n("max");
		int32_t  got  = D2Lib::D2Seed_RandomInRange(lo, hi, mn, mx);
		int32_t  exp  = (int32_t)out->n("ret");
		if (got != exp)
		{
			printf("  FAIL %s[%d] %s(seedLo=0x%08x,seedHi=0x%08x,min=%d,max=%d): expected %d got %d\n",
				file.c_str(), idx, fn.c_str(), lo, hi, mn, mx, exp, got);
			return false;
		}
		return true;
	}
	else if (fn == "D2_CalcDamageBonusByLevel")
	{
		bool enabled = in->n("enabled") != 0;
		int  level   = (int)in->n("level");
		int  got     = D2Lib::D2_CalcDamageBonusByLevel(enabled, level);
		int  exp     = (int)out->n("bonus");
		if (got != exp)
		{
			printf("  FAIL %s[%d] %s(enabled=%d,level=%d): expected %d got %d\n",
				file.c_str(), idx, fn.c_str(), enabled ? 1 : 0, level, exp, got);
			return false;
		}
		return true;
	}

	printf("  FAIL %s[%d]: unknown fn '%s'\n", file.c_str(), idx, fn.c_str());
	return false;
}

static bool run_file(const std::string& path)
{
	std::ifstream f(path, std::ios::binary);
	if (!f)
	{
		printf("  ERROR: cannot open vector file '%s'\n", path.c_str());
		return false;
	}
	std::stringstream ss; ss << f.rdbuf();
	std::string text = ss.str();

	JParser jp(text);
	JVal root = jp.parse();
	if (root.type != JVal::ARR)
	{
		printf("  ERROR: '%s' is not a JSON array of cases\n", path.c_str());
		return false;
	}

	// Show just the file's basename in diagnostics.
	std::string base = path;
	size_t slash = base.find_last_of("/\\");
	if (slash != std::string::npos) base = base.substr(slash + 1);

	int pass = 0, fail = 0;
	for (size_t i = 0; i < root.arr.size(); ++i)
	{
		if (run_case(root.arr[i], (int)i, base)) ++pass;
		else ++fail;
	}
	printf("  %-16s %3d/%d passed%s\n", base.c_str(), pass, pass + fail,
		fail ? "   <<< FAIL" : "");
	return fail == 0;
}

int main(int argc, char** argv)
{
	std::vector<std::string> files;
	if (argc > 1)
	{
		for (int i = 1; i < argc; ++i) files.push_back(argv[i]);
	}
	else
	{
		// Default suite. Add new vector files here as ports are added.
		files.push_back(std::string(D2CONFORM_VECTOR_DIR) + "/rng.json");
		files.push_back(std::string(D2CONFORM_VECTOR_DIR) + "/tohit.json");
		files.push_back(std::string(D2CONFORM_VECTOR_DIR) + "/calcdmgbonus.json");
	}

	printf("d2conform - emulation-based conformance suite\n");
	bool allPass = true;
	for (const std::string& fpath : files)
		if (!run_file(fpath)) allPass = false;

	printf("%s\n", allPass ? "ALL CONFORMANCE VECTORS PASSED" : "CONFORMANCE FAILURE");
	return allPass ? 0 : 1;
}
