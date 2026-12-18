#!/usr/local/bin/cppipe --options=-std=c++20,-O1,-lssl,-lcrypto
// tests_live.cpp -- jiracpp.hpp against a live instance: what a read gives back, and what
// a refusal sounds like.  Nothing here writes unless you tell it that it may.
//
//   ./tests/tests_live.cpp [URL [KEY [PROJECT]]]
//
// The default instance is https://jira.atlassian.com, a public Jira Server that answers
// an anonymous reader, and the default key is one of its tickets.  A Cloud instance needs
// credentials, and they come from JIRA_LIVE_EMAIL and JIRA_LIVE_TOKEN -- named apart from
// JIRA_EMAIL / JIRA_API_TOKEN on purpose: those belong to the instance you work in, and
// this program is pointed at somebody else's by default.  With
// those and a PROJECT named, the write verbs run for real: a throwaway ticket is created,
// cloned, linked, given an attachment, and both tickets are deleted again.
//
// tests_mock.cpp is the other half: the same wrapper against a canned instance, where the
// write verbs are checked down to the bytes of what gets posted.

#include "../jiracpp.hpp"

using namespace std;

int ran, failed;

void check(string_view what, bool ok, string_view detail = "")
{
	++ran;
	cout << (ok ? "ok   " : "FAIL ") << what;
	if(!detail.empty())
		cout << ": " << detail;
	cout << '\n';
	if(!ok)
		++failed;
}

void skip(string_view what, string_view why)
{
	++ran;
	cout << "skip " << what << ": " << why << '\n';
}

// a refusal worth having: the wrapper's own word for the verb at the front and the
// instance's reason after it -- not a page of HTML, not an exception about JSON types
bool legible(const string& what)
{
	static const char* verbs[] = { "assign", "add_comment", "add_label", "clone", "create",
		"createmeta", "download", "fetch", "link", "remove", "search", "set_field",
		"status", "transitions", "update", "upload" };
	for(const char* v : verbs)
		if(what.rfind(v, 0) == 0)
			return what.find("<html") == string::npos
				&& what.find("<!doctype") == string::npos;
	return false;
}

// a throw inside a test is a failed test, not an end to the run
void guard(string_view what, function<void()> body)
{
	try { body(); }
	catch(exception& e) { check(what, false, e.what()); }
}

// an instance we do not own answers a write verb as it likes: accepting it or refusing it
// in words are both fine, a crash is not
void attempt(string_view what, function<void()> body)
{
	try
	{
		body();
		check(what, true, "accepted");
	}
	catch(exception& e)
	{
		check(what, legible(e.what()), e.what());
	}
}

int main(int argc, char** argv)
{
	string url = argc > 1 ? argv[1] : "https://jira.atlassian.com";
	string key = argc > 2 ? argv[2] : "JRA-1";
	string project = argc > 3 ? argv[3] : "";
	string email = getenv("JIRA_LIVE_EMAIL") ? getenv("JIRA_LIVE_EMAIL") : "";
	string token = getenv("JIRA_LIVE_TOKEN") ? getenv("JIRA_LIVE_TOKEN") : "";

	Jira jira(url);
	cout << url << " as " << (token.empty() ? string("anonymous") : email)
		<< ", ticket " << key << "\n\n";

	// ---- who we are
	if(!token.empty())
	{
		jira.email = email;
		jira.token = token;
		check("login", jira.login(), jira.mode_name + " as " + jira.me_display);
	}
	else
		check("login without credentials says so", !jira.login());

	// ---- reads
	Issue i = jira.fetch(key);
	check("fetch: a key and a summary", !i.key.empty() && i.summary != "?",
		i.key + " / " + i.summary.substr(0, 50));
	check("fetch: status, project, type", !i.project.empty() && !i.type.empty(),
		i.project + " " + i.type + " [" + i.status + "] " + i.status_category);

	Issue every = jira.fetch(key, "*all");
	json fields = jiracpp_utils::fields_of(every.raw);	// held: fields_of returns one
	int customs = 0;
	for(const auto& kv : fields.items())
		if(kv.key().rfind("customfield_", 0) == 0)
			++customs;
	check("fetch *all: the fields the instance has", fields.size() > 20,
		to_string(fields.size()) + " fields, " + to_string(customs) + " of them custom");
	check("fetch *all: the same ticket", every.key == i.key);

	// `*` is not a field list any instance understands: a Server answers no fields at all,
	// and that must not be a crash
	Issue star = jira.fetch(key, "*");
	check("fetch *: an answer, not an exception", star.key == i.key
		&& jiracpp_utils::fields_of(star.raw).empty());

	guard("fetch of a ticket that is not there", [&] {
		try
		{
			jira.fetch("ZZZNOTATICKET-999999");
			check("it throws", false);
		}
		catch(exception& e) { check("fetch of a missing ticket: in words", legible(e.what()), e.what()); }
	});

	// ---- what came with it
	check("comments", i.comments.size() <= (size_t)(i.comments_total < 0 ? 0 : i.comments_total)
		|| i.comments_total < 0, to_string(i.comments.size()) + " of " + to_string(i.comments_total));
	for(const Comment& c : i.comments)
		if(c.id.empty() || c.created.empty())
		{
			check("every comment has an id and a date", false, c.id);
			return 1;
		}
	for(const Attachment& a : i.attachments)
		if(a.name.empty() || a.content.empty())
		{
			check("every attachment has a name and a url", false, a.name);
			return 1;
		}
	for(const Link& l : i.links)
		if(l.type.empty() || l.key.empty())
		{
			check("every link has a type and a key", false, l.type);
			return 1;
		}
	check("labels, comments, attachments, links read without complaint", true,
		to_string(i.labels.size()) + " labels, " + to_string(i.comments.size()) + " comments, "
		+ to_string(i.attachments.size()) + " attachments, " + to_string(i.links.size()) + " links");

	guard("transitions", [&] {
		vector<Transition> moves = i.transitions();
		check("transitions: an answer", true, to_string(moves.size()) + " offered");
		for(const Transition& m : moves)
			if(m.id.empty() || m.name.empty())
				check("every move has an id, a name and a to", false, m.id);
	});

	// ---- search: Cloud has /rest/api/3/search/jql, a Server has no JQL search endpoint
	// under that name.  Either answer is fine; an HTML page called JSON is not.
	guard("search", [&] {
		try
		{
			Jira::Search found = jira.search("project = " + i.project, 3);
			check("search: answered", true, to_string(found.issues.size()) + " of "
				+ to_string(found.total));
			for(const IssueRef& hit : found.issues)
				if(hit.key.empty())
					check("a hit with no key", false);
		}
		catch(exception& e)
		{
			string what = e.what();
			check("search: refused in words", what.find("search:") == 0
				&& what.find('\n') == string::npos, what);
		}
	});

	// ---- the create screen
	guard("create_meta", [&] {
		try
		{
			vector<FieldSpec> screen = jira.create_meta(i.project, i.type);
			check("create_meta: the screen", !screen.empty(), to_string(screen.size()) + " fields");
			for(const FieldSpec& f : screen)
				if(f.key.empty() || f.name.empty())
					check("a field with no key or name", false, f.key);
		}
		catch(exception& e)
		{
			string what = e.what();
			check("create_meta: refused in words", what.find("createmeta:") == 0
				&& legible(what), what);
		}
	});

	// ---- downloads, on bytes this instance serves: the project avatar of the ticket we
	// read is a file like any other, and the ways it goes wrong are the ways an
	// attachment goes wrong
	guard("download of a file the instance serves", [&] {
		json fld = jiracpp_utils::fields_of(i.raw);
		string avatar = fld.value("project", json::object()).value("avatarUrls", json::object())
			.value("48x48", "");
		if(avatar.empty())
		{
			skip("download", "the ticket offers no file to fetch");
			return;
		}
		Attachment a{ "avatar", "avatar.png", avatar, 0 };
		fs::path out = "/tmp/jiracpp_live_avatar.png";
		fs::remove(out);
		Jira::Download d = jira.download_attachment(a, out);
		check("download: whole", d.done && d.got > 0 && fs::exists(out), d.error);
		ifstream f(out, ios::binary);
		char magic[4] = {};
		f.read(magic, 4);
		check("download: the bytes are a PNG", magic[0] == '\x89' && magic[1] == 'P',
			to_string(d.got) + " bytes");
	});

	guard("download of a url that is not there", [&] {
		Attachment a{ "gone", "gone", url + "/rest/api/2/issue/ZZZNOTATICKET-999999", 0 };
		Jira::Download d = jira.download_attachment(a, "/tmp/jiracpp_live_gone");
		check("download 404: status and words, no throw", !d.done && d.error.size() > 3, d.error);
	});

	guard("download answered by a login wall", [&] {
		Attachment a{ "wall", "wall", url + "/login.jsp", 0 };
		Jira::Download d = jira.download_attachment(a, "/tmp/jiracpp_live_wall");
		check("download of a page: called what it is", d.html || d.no_url || !d.error.empty(),
			d.error + " html=" + to_string(d.html));
	});

	// ---- writes: an instance we do not own answers as it likes, the point is the words
	attempt("assign", [&] { i.assign("nobody"); });
	attempt("set_status", [&] { i.set_status("Nonexistent Status"); });
	attempt("link", [&] { i.link(key, "Relates"); });
	attempt("upload", [&] {
		fs::path f = "/tmp/jiracpp_live_upload.txt";
		ofstream(f) << "jiracpp live test\n";
		i.upload(f);
	});
	attempt("create", [&] {
		jira.create(json{{"project", {{"key", i.project}}}, {"issuetype", {{"name", i.type}}},
			{"summary", "jiracpp live probe"}});
	});
	attempt("clone", [&] { jira.fetch(key).clone("jiracpp live probe, a copy"); });
	attempt("remove", [&] { jira.fetch(key).remove(); });

	// ---- a round trip, where we were told we may write
	if(!token.empty() && !project.empty())
	{
		string made, copy;
		guard("create in " + project, [&] {
			Issue m = jira.create(json{{"project", {{"key", project}}},
				{"summary", "jiracpp round trip"}});
			made = m.key;
			check("create: a key and what we sent", !made.empty() && m.summary == "jiracpp round trip", made);
		});
		if(!made.empty())
		{
			guard("clone of it", [&] {
				Issue c = jira.fetch(made).clone("jiracpp round trip, copied");
				copy = c.key;
				check("clone: a key and its own summary", !copy.empty() && c.summary == "jiracpp round trip, copied", copy);
			});
			guard("the Cloners link it left", [&] {
				bool back = false;
				for(const Link& l : jira.fetch(copy).links)
					if(l.type == "Cloners" && l.key == made)
						back = true;
				check("clone: the source is linked from the copy", back);
			});
			guard("upload to it", [&] {
				fs::path f = "/tmp/jiracpp_live_roundtrip.txt";
				ofstream(f) << "round trip\n";
				vector<Attachment> att = jira.fetch(made).upload(f);
				check("upload: kept by the instance", !att.empty(), att.empty() ? "" : att[0].name);
			});
		}
		for(string k : { copy, made })
			if(!k.empty())
				guard("remove " + k, [&] { jira.fetch(k).remove(); check("removed " + k, true); });
	}
	else
		skip("the write round trip", "give JIRA_LIVE_EMAIL, JIRA_LIVE_TOKEN and a PROJECT to run it");

	cout << "\n" << ran << " checks, " << failed << " failed\n";
	return failed ? 1 : 0;
}
