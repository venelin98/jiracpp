#!/usr/local/bin/cppipe --options=-std=c++20,-O1,-lssl,-lcrypto
// tests_mock.cpp -- jiracpp.hpp against a Jira made of canned answers: the write verbs,
// the paged create screen, the download and its retries, and the words a refusal comes
// back in.  No network, no credentials: ./tests/tests_mock.cpp
//
// tests_live.cpp is the other half: the same wrapper against a real instance.
//
// The fake instance is an httplib::Server on a local port that answers the handful of
// paths the wrapper speaks.  It is deliberately strict about what a create takes -- one
// customfield is demanded -- so that the hint a refused create carries is worth
// checking, and it answers `fields=*` with `"fields": null` the way a Server does.

#include "../jiracpp.hpp"

#include <thread>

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

// a throw inside a test is a failed test, not an end to the run
void guard(string_view what, function<void()> body)
{
	try { body(); }
	catch(exception& e) { check(what, false, e.what()); }
}

// what the fake instance holds for T-1: everything a read gives, the copyable half and
// the half a clone has to leave behind
json ticket()
{
	return json{
		{"summary", "the source"},
		{"description", "what happened"},
		{"environment", "the bench"},
		{"labels", {"audio", "verified"}},
		{"components", json::array({{{"id", "c1"}, {"name", "player"}}})},
		{"versions", json::array({{{"id", "v1"}, {"name", "1.0"}}})},
		{"fixVersions", json::array({{{"id", "f1"}, {"name", "2.4"}}})},
		{"duedate", "2026-04-01"},
		{"priority", {{"id", "3"}, {"name", "Major"}}},
		{"parent", {{"key", "P-1"}}},
		{"security", {{"id", "10"}, {"name", "Internal"}}},
		{"project", {{"id", "42"}, {"key", "P"}, {"name", "Project"}}},
		{"issuetype", {{"id", "149"}, {"name", "Bug"}}},
		{"customfield_7", {{"id", "opt1"}, {"value", "Sev 2"}}},
		{"customfield_8", nullptr},
		{"customfield_9", "written by hand"},
		{"customfield_10", {{"type", "doc"}, {"content", json::array()}}},
		{"assignee", {{"accountId", "someone"}, {"displayName", "Someone"}}},
		{"reporter", {{"accountId", "me"}}},
		{"status", {{"name", "In Progress"}, {"statusCategory", {{"key", "indeterminate"}}}}},
		{"resolution", {{"name", "Fixed"}}},
		{"resolutiondate", "2026-01-01T00:00:00.000+0000"},
		{"created", "2025-12-01T10:00:00.000+0000"},
		{"updated", "2025-12-05T10:00:00.000+0000"},
		{"votes", {{"voteCount", 4}}},
		{"watches", {{"watchCount", 1}}},
		{"worklog", {{"total", 2}}},
		{"comment", {{"total", 2}, {"comments", json::array({
			{{"id", "11"}, {"body", "first"}, {"created", "2025-12-02T10:00:00.000+0000"},
				{"author", {{"displayName", "Someone"}}}},
			{{"id", "12"}, {"body", "second"}, {"created", "2025-12-03T10:00:00.000+0000"},
				{"author", {{"displayName", "Other"}}}}})}}},
		{"attachment", json::array({
			{{"id", "5"}, {"filename", "trace.log"}, {"size", 11},
				{"content", "http://127.0.0.1/file/trace"}}})},
		{"issuelinks", json::array({
			{{"id", "9"}, {"type", {{"name", "Blocks"}, {"outward", "blocks"}, {"inward", "is blocked by"}}},
				{"outwardIssue", {{"key", "P-9"}, {"fields", {{"summary", "the other"},
					{"status", {{"name", "Open"}}}}}}}}})},
	};
}

// The fake instance: an httplib server on a local port, on a thread of its own, answering
// the handful of paths the wrapper speaks.  Nothing is stubbed inside the wrapper -- it
// builds a client and sends HTTP at this -- so what the tests assert about a create is a
// claim about bytes on a socket.  The handlers keep what arrived in the members below,
// which is where the checks read it from afterwards.
struct Fake
{
	httplib::Server srv;
	thread serve;
	int port = 0;

	json posted;						// the fields of the last create
	string posted_link;					// the body of the last issueLink
	string deleted;						// the path a DELETE came for
	string uploaded, token_sent;		// how the upload arrived, and the header it came with
	httplib::MultipartFormData part;	// the file part of the last upload
	json answer_key = { {"id", "101"}, {"key", "T-2"}, {"self", "s"} };	// a create answers
	int creates = 0, links = 0, dels = 0, attach_posts = 0;
	int big_try = 0;					// the download that is answered 500 once

	void start();
	void stop() { srv.stop(); serve.join(); }
};

// the answers, then the port they are served on: bound before the thread starts, and the
// caller waits for the listener rather than racing it
void Fake::start()
{
	srv.Get("/rest/api/2/myself", [](const httplib::Request&, httplib::Response& rep) {
		rep.set_content(json{{"accountId", "me"}, {"displayName", "Test Me"}}.dump(), "application/json"); });

	// one ticket: `fields=*` answers null, as a Server does
	srv.Get("/rest/api/2/issue/T-1", [](const httplib::Request& req, httplib::Response& rep) {
		json fields = req.get_param_value("fields") == "*" ? json(nullptr) : ticket();
		rep.set_content(json{{"id", "100"}, {"key", "T-1"}, {"self", "s"}, {"fields", fields}}.dump(),
			"application/json"); });
	srv.Get("/rest/api/2/issue/T-2", [](const httplib::Request&, httplib::Response& rep) {
		json f = ticket();
		f["summary"] = "the copy";
		rep.set_content(json{{"id", "101"}, {"key", "T-2"}, {"self", "s"}, {"fields", f}}.dump(),
			"application/json"); });

	// the create screen, paged: 150 types with Bug last, three fields of which one
	// customfield is demanded (and the reporter, which the instance fills in itself)
	srv.Get("/rest/api/2/issue/createmeta/P/issuetypes",
		[](const httplib::Request& req, httplib::Response& rep) {
		string asked = req.get_param_value("startAt");
		int at = asked.empty() ? 0 : stoi(asked);
		json list = json::array();
		for(int n = at; n < min(150, at + 100); ++n)
			list.push_back(json{{"id", to_string(n)}, {"name", n == 149 ? "Bug" : "Type " + to_string(n)}});
		rep.set_content(json{{"startAt", at}, {"maxResults", 100}, {"total", 150},
			{"issueTypes", list}}.dump(), "application/json"); });
	srv.Get("/rest/api/2/issue/createmeta/P/issuetypes/149",
		[](const httplib::Request&, httplib::Response& rep) {
		json summary{
			{"key", "summary"}, {"name", "Summary"}, {"required", true},
			{"schema", {{"type", "string"}}}};
		json reporter{
			{"key", "reporter"}, {"name", "Reporter"}, {"required", true},
			{"schema", {{"type", "user"}}}};
		json severity{
			{"key", "customfield_7"}, {"name", "Severity"}, {"required", true},
			{"hasDefaultValue", false},
			{"schema", {{"type", "option"},
				{"system", "com.atlassian.jira.plugin.system.customfieldtypes:select"}}},
			{"allowedValues", json::array({json{{"id", "opt1"}, {"value", "Sev 2"}}})},
			{"autoCompleteUrl", "http://x/user/search"}};
		rep.set_content(json{{"startAt", 0}, {"maxResults", 100}, {"total", 3},
			{"fields", json::array({summary, reporter, severity})}}.dump(), "application/json"); });

	// a create: demanded field missing -> 400 in the instance's own words
	srv.Post("/rest/api/2/issue", [&](const httplib::Request& req, httplib::Response& rep) {
		++creates;
		posted = json::parse(req.body).value("fields", json::object());
		if(!posted.contains("customfield_7"))
		{
			rep.status = 400;
			json errors{ {"customfield_7", "Field 'customfield_7' is required."} };
			rep.set_content(json{{"errorMessages", json::array()}, {"errors", errors}}.dump(),
				"application/json");
			return;
		}
		rep.status = 201;
		rep.set_content(answer_key.dump(), "application/json"); });

	srv.Post("/rest/api/2/issueLink", [&](const httplib::Request& req, httplib::Response& rep) {
		++links;
		posted_link = req.body;
		rep.status = 201; });

	// an attachment: what the wrapper posted is checked, what it kept is answered
	srv.Post("/rest/api/2/issue/T-1/attachments", [&](const httplib::Request& req, httplib::Response& rep) {
		++attach_posts;
		// httplib parses the multipart body away: what the wrapper sent is in the part
		uploaded = req.is_multipart_form_data() ? "multipart" : req.body;
		part = req.get_file_value("file");
		token_sent = req.get_header_value("X-Atlassian-Token");
		rep.set_content(json{{"isError", false}, {"attached", json::array({
			json{{"id", "777"}, {"filename", part.filename}, {"size", (long long)part.content.size()},
				{"content", "http://127.0.0.1/file/777"}}})}}.dump(), "application/json"); });

	// a create screen of a project we cannot see
	srv.Get("/rest/api/2/issue/createmeta/NOPE/issuetypes",
		[](const httplib::Request&, httplib::Response& rep) {
		rep.status = 404;
		rep.set_content(json{{"errorMessages", json::array({"Project does not exist"})},
			{"errors", json::object()}}.dump(), "application/json"); });

	srv.Get("/rest/api/2/issue/T-1/transitions", [](const httplib::Request&, httplib::Response& rep) {
		rep.set_content(json{{"transitions", json::array()}}.dump(), "application/json"); });

	srv.Delete("/rest/api/2/issue/T-1", [&](const httplib::Request& req, httplib::Response& rep) {
		++dels;
		deleted = req.path;
		rep.status = 204; });

	// a file over a redirect, and the ways a download goes wrong
	srv.Get("/file/trace", [](const httplib::Request&, httplib::Response& rep) {
		rep.set_header("Content-Type", "application/octet-stream");
		rep.set_header("Content-Length", "11");
		rep.set_content("hello file\n", "application/octet-stream"); });
	srv.Get("/file/big", [&](const httplib::Request&, httplib::Response& rep) {
		if(++big_try == 1)
		{
			rep.status = 500;
			rep.set_content("{}", "application/json");
			return;
		}
		rep.set_header("Content-Type", "application/octet-stream");
		rep.set_content(string(5000, 'x'), "application/octet-stream"); });
	srv.Get("/file/html", [](const httplib::Request&, httplib::Response& rep) {
		rep.set_header("Content-Type", "text/html");
		rep.set_content("<!doctype html><html><body>Sign in</body></html>", "text/html"); });
	srv.Get("/file/gone", [](const httplib::Request&, httplib::Response& rep) {
		rep.status = 404;
		rep.set_content(json{{"errorMessages", json::array({"Attachment does not exist"})},
			{"errors", json::object()}}.dump(), "application/json"); });

	port = srv.bind_to_any_port("127.0.0.1");
	serve = thread([&] { srv.listen_after_bind(); });
	while(!srv.is_running())
		this_thread::yield();
}

int main()
{
	Fake fake;
	fake.start();

	Jira jira("http://127.0.0.1:" + to_string(fake.port));
	jira.email = "me@example.com";
	jira.token = "token";

	// ---- the read half, on answers the modelled fields come from
	guard("login", [&] {
		check("login", jira.login(), jira.mode_name);
		check("we are who the instance says", jira.me_id == "me" && jira.me_display == "Test Me"); });

	Issue i = jira.fetch("T-1");
	guard("fetch reads the modelled fields", [&] {
		check("key", i.key == "T-1");
		check("summary", i.summary == "the source");
		check("status", i.status == "In Progress" && i.status_category == "indeterminate");
		check("project and type", i.project == "P" && i.type == "Bug");
		check("labels", i.labels.size() == 2 && i.has_label("VERIFIED"));
		check("description", i.description == "what happened");
		check("comments", i.comments.size() == 2 && i.comments[1].author_display == "Other");
		check("comments_total", i.comments_total == 2);
		check("attachments", i.attachments.size() == 1 && i.attachments[0].size == 11);
		check("links", i.links.size() == 1 && i.links[0].key == "P-9" && i.links[0].type == "Blocks"
			&& i.links[0].outward == "blocks"); });

	guard("a Server's `fields=*` is an empty answer, not a crash", [&] {
		Issue star = jira.fetch("T-1", "*");
		check("no fields, no throw", jiracpp_utils::fields_of(star.raw).empty());
		check("the key still stands", star.key == "T-1"); });

	guard("transitions", [&] {
		// the fake instance has none: an empty list is an answer, not an error
		check("no moves offered", i.transitions().empty()); });

	// ---- the create screen
	vector<FieldSpec> screen;
	guard("create_meta pages and reads the screen", [&] {
		screen = jira.create_meta("P", "Bug");
		check("the type was found past the first page", screen.size() == 3, to_string(screen.size()));
		for(const FieldSpec& f : screen)
		{
			if(f.key == "summary")
				check("summary required", f.required && f.type == "string");
			if(f.key == "customfield_7")
				check("the demanded customfield, with its options",
					f.required && f.name == "Severity" && f.allowed.size() == 1
					&& f.raw["schema"]["system"].get<string>().find("customfieldtypes") != string::npos);
		} });

	guard("create_meta of a type that is not there", [&] {
		try { jira.create_meta("P", "Nope"); check("it throws", false); }
		catch(exception& e) {
			check("it names the types that are", string(e.what()).find("Type 0") != string::npos, e.what()); } });

	guard("create_meta of a project that is not there", [&] {
		try { jira.create_meta("NOPE", "Bug"); check("it throws", false); }
		catch(exception& e) { check("with what the instance said",
			string(e.what()).find("Project does not exist") != string::npos, e.what()); } });

	// ---- create
	string made;
	guard("create posts what it is given", [&] {
		Issue m = jira.create(json{{"project", {{"key", "P"}}}, {"issuetype", {{"name", "Bug"}}},
			{"summary", "a new one"}, {"customfield_7", {{"id", "opt1"}}},
			{"labels", {"audio"}}});
		made = m.key;
		check("the key from the answer", made == "T-2");
		check("filled from what we sent, not read back", m.summary == "a new one"
			&& m.project == "P" && m.type == "Bug");
		check("status is not claimed", m.status == "?");
		check("posted as written", fake.posted["project"]["key"] == "P"
			&& fake.posted["issuetype"]["name"] == "Bug"
			&& fake.posted["customfield_7"]["id"] == "opt1"); });

	guard("a create that is refused says what the screen demands", [&] {
		try {
			jira.create(json{{"project", {{"key", "P"}}}, {"issuetype", {{"name", "Bug"}}},
				{"summary", "missing the severity"}});
			check("it throws", false);
		} catch(exception& e) {
			string what = e.what();
			check("the instance's own words", what.find("customfield_7") != string::npos);
			check("and what the screen demands", what.find("Severity (customfield_7)") != string::npos, what);
			check("not the reporter, which the instance fills in",
				what.find("Reporter (reporter)") == string::npos); } });

	// ---- clone
	json cloned;
	guard("clone carries the copyable half and no more", [&] {
		jira.fetch("T-1").clone("the copy");
		cloned = fake.posted;
		for(const char* k : { "description", "environment", "labels", "components", "versions",
			"fixVersions", "duedate", "priority", "parent", "security", "customfield_7",
			"customfield_9", "customfield_10" })
			check(string("carried ") + k, cloned.contains(k));
		for(const char* k : { "assignee", "reporter", "status", "resolution", "resolutiondate",
			"created", "updated", "votes", "watches", "worklog", "comment", "attachment",
			"issuelinks", "customfield_8" })
			check(string("left behind ") + k, !cloned.contains(k));
		check("the summary is the caller's", cloned["summary"] == "the copy");
		check("project and type spelled for a create",
			cloned["project"] == json{{"key", "P"}} && cloned["issuetype"] == json{{"name", "Bug"}});
		check("a customfield goes back as the instance gave it",
			cloned["customfield_7"] == ticket()["customfield_7"]);
		check("labels, components and versions as they were",
			cloned["labels"] == ticket()["labels"] && cloned["components"] == ticket()["components"]
			&& cloned["fixVersions"] == ticket()["fixVersions"]); });

	guard("clone puts a Cloners link back", [&] {
		check("one link for one clone", fake.links == 1, to_string(fake.links));
		json l = json::parse(fake.posted_link);
		check("the new ticket is the inward side", l["inwardIssue"]["key"] == "T-2"
			&& l["outwardIssue"]["key"] == "T-1" && l["type"]["name"] == "Cloners"); });

	guard("clone with CHANGED and no link", [&] {
		jira.fetch("T-1").clone("elsewhere", json{{"project", {{"key", "Q"}}},
			{"parent", nullptr}}, false);
		check("CHANGED wins over the copy", fake.posted["project"] == json{{"key", "Q"}}
			&& fake.posted["parent"].is_null());
		check("no link posted", fake.links == 1, to_string(fake.links)); });

	guard("clone without a summary", [&] {
		try { jira.fetch("T-1").clone(""); check("it throws", false); }
		catch(exception& e) { check("and says why", string(e.what()).find("summary") != string::npos); } });

	// ---- link, upload, remove
	guard("link", [&] {
		jira.fetch("T-1").link("P-9", "Blocks");
		json l = json::parse(fake.posted_link);
		check("posted as the endpoint asks", l["inwardIssue"]["key"] == "T-1"
			&& l["outwardIssue"]["key"] == "P-9" && l["type"]["name"] == "Blocks"); });

	guard("upload", [&] {
		fs::path file = "/tmp/jiracpp_mock_trace.log";
		ofstream(file) << "hello file\n";
		vector<Attachment> att = jira.fetch("T-1").upload(file);
		check("what the instance kept comes back", att.size() == 1 && att[0].id == "777"
			&& att[0].name == "jiracpp_mock_trace.log" && att[0].size == 11,
			att.empty() ? "" : att[0].name);
		check("one part, named file, with the filename and the bytes",
			fake.uploaded == "multipart" && fake.part.name == "file" && fake.part.filename == "jiracpp_mock_trace.log"
			&& fake.part.content == "hello file\n", fake.uploaded + " / " + fake.part.filename);
		check("and the header that lets an instance take it", fake.token_sent == "no-check", fake.token_sent); });

	guard("remove", [&] {
		jira.fetch("T-1").remove();
		check("a DELETE for that key", fake.dels == 1 && fake.deleted == "/rest/api/2/issue/T-1"); });

	// ---- downloads: the file, a wire that quit, a login wall, a 404
	guard("download of an attachment's url", [&] {
		Attachment a{ "5", "trace.log", "http://127.0.0.1:" + to_string(fake.port) + "/file/trace", 11 };
		Jira::Download d = jira.download_attachment(a, "/tmp/jiracpp_mock_trace.log");
		check("in place and whole", d.done && d.got == 11, d.error); });

	guard("download retried after the instance said 500", [&] {
		Attachment a{ "6", "big", "http://127.0.0.1:" + to_string(fake.port) + "/file/big", 0 };
		Jira::Download d = jira.download_attachment(a, "/tmp/jiracpp_mock_big");
		check("came back whole on the second try", d.done && d.got == 5000 && d.attempts == 2,
			d.error + " attempts=" + to_string(d.attempts)); });

	guard("download answered by a login wall", [&] {
		Attachment a{ "6", "gate", "http://127.0.0.1:" + to_string(fake.port) + "/file/html", 0 };
		Jira::Download d = jira.download_attachment(a, "/tmp/jiracpp_mock_html");
		check("says it is HTML, and does not save it", d.html && !d.done && d.got == 0
			&& !fs::exists("/tmp/jiracpp_mock_html")); });

	guard("download of an attachment that is not there", [&] {
		Attachment a{ "6", "gone", "http://127.0.0.1:" + to_string(fake.port) + "/file/gone", 0 };
		Jira::Download d = jira.download_attachment(a, "/tmp/jiracpp_mock_gone");
		check("the status and the instance's words, no throw", !d.done && d.status == 404
			&& d.error.find("Attachment does not exist") != string::npos, d.error); });

	// ---- the parts that are not requests
	guard("the words a refusal comes back in", [&] {
		Jira::Reply r;
		r.status = 400;
		r.body = json{{"errorMessages", json::array({"Can not edit the issue"})},
			{"errors", {{"summary", "This field is required."}}}}.dump();
		check("both halves of a Jira error body on one line",
			jira.err_text(r) == "Can not edit the issue | summary: This field is required.",
			jira.err_text(r));
		r.body = "<!doctype html><html><body>Sign in</body></html>";
		check("an answer that is not JSON is quoted, not parsed",
			jira.err_text(r).find("<!doctype") != string::npos); });

	guard("the helpers", [&] {
		using namespace jiracpp_utils;
		check("fields_of turns a null into an object",
			fields_of(json{{"fields", nullptr}}).is_object()
			&& fields_of(json{{"fields", {{"a", 1}}}})["a"] == 1
			&& fields_of(json()).is_object());
		json f = ticket();
		f["customfield_2"] = nullptr;
		json keep = clone_fields(f);
		check("clone_fields skips what has no value", !keep.contains("customfield_8")
			&& !keep.contains("customfield_2") && keep.contains("customfield_9"));
		check("clone_fields of a null answer is empty", clone_fields(json()).empty());
		check("named reads however a create spelled it",
			named("P", "key") == "P" && named(json{{"key", "P"}}, "key") == "P"
			&& named(json{{"id", 42}}, "key") == "42"
			&& named(json{{"name", "Bug"}, {"id", "149"}}, "name") == "Bug");
		json paged = json{{"startAt", 0}, {"total", 7}, {"fields", json::array({1, 2})}};
		check("listed reads both shapes", listed(paged, "fields").size() == 2
			&& listed(json{{"values", json::array({1})}}, "issueTypes").size() == 1
			&& listed(json{{"issueTypes", json::array({1})}}, "issueTypes").size() == 1);
		check("listed_total says what it was told", listed_total(paged) == 7 && listed_total(json()) == -1);
		check("is_html knows a login wall", is_html(" <!DOCTYPE html>\n<html>") && !is_html("{}"));
		check("sanitize_name keeps a name to one path component",
			sanitize_name("a/b c") == "a_b c" && sanitize_name("x\ny") == "xy");
		check("jql_quote quotes what a query needs", jql_quote("Dechkov, \"V\"") == "\"Dechkov, \"\"V\"\"\"");
		check("labels are matched as the instance matches them",
			same_word("Needs-Trace", "needs-trace") && !same_word("a", "ab")); });

	fake.stop();

	cout << "\n" << ran << " checks, " << failed << " failed\n";
	return failed ? 1 : 0;
}
