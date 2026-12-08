// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Venelin Dechkov -- distributed under the MIT license, the
// text of which is in the LICENSE file that ships with this header.

// jiracpp.hpp -- wrapper over the Jira REST API
// Dependencies: (httplib + nlohmann::json).
// One header: nothing to build, nothing to link beyond -lssl -lcrypto.

#pragma once

// OpenSSL is not optional here.  Every Jira worth talking to is https, and
// httplib compiles https away unless this is set before its include: defined at
// the source, so a program cannot end up with a wrapper that only speaks plain
// http.  The one rule it puts on the includer: include this header before
// <httplib.h>, or define the macro yourself if you include httplib first.
#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
#define CPPHTTPLIB_OPENSSL_SUPPORT 1
#endif

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

// ------------------------------------------------------------------- the API --
struct Attachment
{
	std::string id, name, content;
	long long size = 0;
};

// one issuelink: the link type and the linked issue
struct Link
{
	std::string type;	// link type name, e.g. "Resolves"
	std::string inward, outward;	// link verbs, e.g. "resolved by" / "resolves"
	std::string key;	// key of the linked issue
	std::string summary;	// summary of the linked issue
};

// one comment on a ticket.  body is what Jira stores, in whatever form that
// instance keeps it: plain text with wiki markup on a Server, and on a current
// Cloud the /rest/api/2 endpoint still hands it over as text while its own editor
// keeps something richer.  Read it; do not write it back through comment().
struct Comment
{
	std::string id;
	std::string author_id, author_name, author_display;	// as the assignee fields
	std::string created, updated;
	std::string body;
};

// What we ask an instance to send back, and how much of it at a time.  Part of
// jiracpp_utils, not of the API: they are the shape of a request, not something
// a caller tunes.  They are the one piece of that namespace above the classes,
// because the search declaration names them as its defaults.
namespace jiracpp_utils
{
	// per hit, what a search says about a ticket.  Name more fields if your JQL
	// needs them; description, attachments and links never come back from a
	// search, that is what IssueRef::fetch is for.
	inline constexpr const char* SEARCH_FIELDS = "summary,status,issuetype,project,assignee,created,updated";

	// the whole ticket, for fetch(): everything an Issue carries beyond what a
	// search already sends.  A doc node comes back for description on a current
	// Cloud, so read it as a string only when it is one.  comment is the inline
	// block, not the whole discussion -- see Issue::comments.
	inline constexpr const char* ISSUE_FIELDS
		= "summary,status,project,assignee,issuetype,issuelinks,attachment,created,updated,description,comment";

	// the most a current Jira answers at once, and the most pages we ask for
	enum { SEARCH_PAGE = 100, SEARCH_MAX_PAGES = 100 };
}

class Jira;
class Issue;

// what a JQL search gives you per hit: enough to name a ticket, sort it and
// pick the ones worth fetching.  The body -- description, attachments, links --
// is Issue, and IssueRef::fetch is the step between them.  The split is Jira's
// own: search answers with these, the issue endpoint answers with a ticket.
class IssueRef
{
public:
	// An issue is read out of an answer, and `from` is the instance that gave
	// it: kept as a reference, so the verbs below need no Jira argument and there
	// is no state where it is unset.  There is no other way to build one, which
	// is what makes that safe -- as long as the Jira outlives the issues read
	// from it, which it does when you hold one instance for a whole run.
	// The one price: with a reference member the class is copy-constructible but
	// not assignable.  Nothing here assigns an issue, and if something ever
	// wants to, the compiler says so rather than leaving it pointing elsewhere.
	IssueRef(Jira& from, const json& answer);

	std::string key;	// e.g. DEMO-4271
	std::string title;	// summary
	std::string type;	// issuetype name
	std::string status;
	std::string project;
	std::string created, updated;	// Jira's own timestamps, as it prints them
	std::string assignee_id, assignee_name, assignee_display;
	json raw;

	// the whole ticket: this is the index entry, fetch() is the issue.
	// One request per hit, so ask for it only about the ones you need.
	Issue fetch() const;

	// the instance this came from: the verbs above go through it, and so does
	// the rare call that wants the url or the credentials of an issue you hold.
	Jira& jira;

protected:
	// the fields every answer has, a search one included
	void read_fields(const json&);
};

class Issue : public IssueRef
{
public:
	Issue(Jira& from, const json& answer);

	std::string description;
	std::vector<Attachment> attachments;
	std::vector<Link> links;	// the issuelinks as Jira reports them
	std::vector<Comment> comments;	// what the answer carried, oldest first

	// Comments come with the ticket as one block, and an instance answers that
	// block with the first page of the discussion (50 today): comments_total is
	// what the ticket says it has, -1 when the answer did not say -- no comment
	// block at all (a search hit, or fields=comment left out), or a block with no
	// total in it.  So comments.size() can be below comments_total, which
	// comments_truncated() is the test for; the paginated /issue/<key>/comment
	// endpoint is not wrapped (see TODO.md).
	long comments_total = -1;
	bool comments_truncated() const
	{
		return comments_total >= 0 && (long)comments.size() < comments_total;
	}

	// assign the issue to the user with the given account id
	void assign(std::string_view user_id);

	// drop the assignee -- assign("") is not the same request, Jira wants
	// accountId explicitly null to mean "nobody"
	void unassign();

	// write one field of this ticket.  `field` is what the update endpoint takes:
	// an internal id such as customfield_20401.  A field's *name* means something
	// only to JQL -- an update that names a field the instance does not know is
	// answered 2xx having written nothing.
	//
	// The value is whatever shape that field wants: a string, a number, an array,
	// {"id":"<workspace>:<object>"} for a CMDB/Assets reference.  null clears.
	//
	// A 2xx is not the answer to "did it change?": get the shape wrong and the
	// instance answers 204 while dropping the value.  So the field is read back
	// and compared, and this throws when it is not there afterwards.  Our copy is
	// updated with what came back, so raw does not go stale behind your back.
	void set_field(std::string field, const json& value);

	// add a comment; returns the id Jira gave it ("" if it did not say).  It does
	// not touch `comments`: that list is what the fetch read, and inventing the
	// author and the timestamp of a comment we just made is not the same thing.
	std::string comment(std::string text);
};

// ---------------------------------------------------------------- connection --
class Jira
{
public:
	explicit Jira(std::string url_in) : url(std::move(url_in)) {}

	std::string url;
	std::string token, email, user;
	bool insecure = false;

	// the auth the instance accepted (probe), and who it is
	enum Mode { NONE, BASIC_EMAIL, BASIC_USER, BEARER, BASIC_GUESS };
	Mode mode = NONE;
	std::string mode_name;
	std::string me_name, me_id, me_display;

	struct Reply { int status = 0; std::string body; };

	// What a download came back as.  Nothing is reported and little is thrown:
	// an attachment that is missing is fatal for a ticket and a shrug for an
	// optional plugin section, and only the caller has the words for the
	// difference.  Read the flags, say it in your own voice.
	struct Download
	{
		bool done = false;	// the file is in place and complete
		long long got = 0;	// bytes that arrived (0 = nothing arrived)
		long long want = 0;	// the size we asked for (0 = we did not know)
		int status = 0;		// HTTP status of the last attempt (0 = no answer)
		std::string error;		// what the instance said, err_text() already read
		bool no_url = false;	// nothing was offered to download from
		bool html = false;	// an HTML page came back (SSO / token rejected?)
		// (got > 0 && !done && status 2xx && want > 0: it came down truncated)
	};

	// one httplib client per host, built on first use and kept.  The map owns
	// them; client_for() hands out a borrowed pointer, good until this Jira goes
	// away or probe() rebuilds the set.  A unique_ptr makes that the whole story
	// -- and it is why a Jira is not copyable, which nothing here wants to be.
	std::map<std::string, std::unique_ptr<httplib::Client>> clients;

	Reply get(std::string path);
	Reply post(std::string path, std::string body, std::string content_type = "application/json");
	Reply put(std::string path, std::string body, std::string content_type = "application/json");

	// readable error text out of a Jira error body
	std::string err_text(Reply);

	// probe what auth the instance accepts, fill me_*; false when nothing worked
	bool probe();

	// one issue, every field the wrapper knows about; throws on a bad answer
	Issue fetch(std::string key);

	// a JQL query: everything it matches, paged for you; hits are IssueRefs.
	//
	// /rest/api/3/search/jql is what a current Jira has: a cursor (nextPageToken
	// + isLast), no startAt, and no fields unless you name them.  Jira Server
	// never had that endpoint, and we do not speak the deprecated /search it
	// does have: it answers 404 and we say so.
	//
	// limit caps how many come back (0 = all of them, as far as SEARCH_PAGE *
	// SEARCH_MAX_PAGES reaches); total is what the instance says it found, -1
	// when it would not say; truncated says we stopped before the end.
	struct Search
	{
		std::vector<IssueRef> issues;
		long long total = -1;
		bool truncated = false;
	};
	Search search(std::string jql, long long limit = 0, std::string fields = jiracpp_utils::SEARCH_FIELDS);

	// one attachment into the local file `out` (its content URL, its size)
	Download download_attachment(const Attachment& att, std::string out);

	// the same machinery for any file the instance serves: an absolute URL (a
	// content link, usually on the storage host) or a path on this instance
	// (a plugin's export).  A 303 to the storage behind Jira is followed by the
	// client.  want = 0 means "we do not know how big it should be".
	//
	// The bytes arrive in <out>.part and are renamed at the end; <out> is never
	// written any other way, so a file sitting there is a finished download.
	// A transfer that did not finish never renames: killed in the middle, the
	// part is left and the next call resumes it with a Range; answered short by
	// the server, the part is deleted and the next call starts over.
	// A local I/O failure throws; anything the *server* did is in Download.
	Download download(std::string url, std::string out, long long want = 0);

	// rename into place, the last step of a download.  false when the rename
	// failed -- the part file is then still there for the next run.
	static bool move_file(std::string from, std::string to);

	httplib::Client* client_for(std::string full_url);
};

// ------------------------------------------------------------------ plumbing --
// not for callers: what the classes use among themselves.  Nothing from here
// reaches the includer: a body that wants these names takes them with
// `using namespace jiracpp_utils;` inside itself, never at file scope.
namespace jiracpp_utils
{
	// what a request came back as: an answer with a status, or status 0 when the
	// connection never got one
	inline Jira::Reply as_reply(const httplib::Result& res)
	{
		if(!res)
			return {};
		return { res->status, res->body };
	}

	// the wrapper's own words: plain text on stderr, indented two spaces and
	// nothing else -- no colour, no "ok", no level.  That part belongs to the
	// program using this writes its own ok / skip / warn lines around it.
	inline void log(std::string_view what)
	{
		std::cerr << "  " << what << "\n";
	}

	// '/' and control characters would make a mess of a file name
	inline std::string sanitize_name(std::string name)
	{
		std::string out;
		for(char c : name)
		{
			if(c == '/') out += '_';
			else if(c != '\n' && c != '\r' && c != '\t')
				out += c;
		}
		return out;
	}

	// bytes in a file; 0 when there is no such file (a download asks a lot: is the
	// part there, is it complete, is the answer empty?)
	inline long long file_bytes(std::string path)
	{
		std::error_code ec;
		std::uintmax_t n = fs::file_size(path, ec);
		return ec ? 0 : (long long)n;
	}
	// "scheme://host[:port]" prefix of a URL
	inline std::string base_of(std::string full_url)
	{
		size_t pos = full_url.find("://");
		if(pos == std::string::npos)
			return full_url;
		size_t end = full_url.find('/', pos + 3);
		return full_url.substr(0, end);
	}

	// path+query part of a URL
	inline std::string path_of(std::string full_url)
	{
		size_t pos = full_url.find("://");
		if(pos == std::string::npos)
			return full_url;
		size_t end = full_url.find('/', pos + 3);
		return end == std::string::npos ? "/" : full_url.substr(end);
	}

	// a value going into a query string.  JQL is full of spaces, quotes, & and =,
	// and httplib sends the path we hand it exactly as it is.
	inline std::string url_encode(std::string s)
	{
		static const char* hex = "0123456789ABCDEF";
		std::string out;
		for(unsigned char c : s)
		{
			if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
				|| c == '-' || c == '_' || c == '.' || c == '~')
				out += char(c);
			else
			{
				out += '%';
				out += hex[c >> 4];
				out += hex[c & 0xf];
			}
		}
		return out;
	}
	// Did the answer take what we wrote?  The instance says more around a reference
	// than we sent it: an Assets field hands back {"workspaceId":…,"id":…,
	// "objectId":…} for the {"id":…} we put in, and a multi-select answers in its
	// own order.  So every entry we sent has to be in there, matched on its "id" when
	// it has one and whole when it does not.  Anything simpler -- a string, a number,
	// a bool, null to clear -- has to come back exactly as it went.
	inline bool field_took(const json& got, const json& want)
	{
		auto same = [&](const json& g, const json& w)
		{
			if(w.is_object() && w.contains("id"))
				return g.is_object() && g.value("id", json()) == w["id"];
			return g == w;
		};

		if(want.is_array())
		{
			if(!got.is_array())
				return false;
			for(const json& w : want)
			{
				bool found = false;
				for(const json& g : got)
					if(same(g, w))
					{
						found = true;
						break;
					}
				if(!found)
					return false;
			}
			return true;
		}
		if(want.is_object())
			return same(got, want);
		return got == want;
	}
}

// -------------------------------------------------- the classes, out of line --
inline IssueRef::IssueRef(Jira& from, const json& j) : jira(from)
{
	if(!j.is_object() || !j.contains("key"))
		throw std::runtime_error("unexpected JSON (wrong /rest/api version?)");

	raw = j;
	key = j.value("key", "");
	read_fields(j);
}

// missing ones print "?": an answer that named no status is still an answer
inline void IssueRef::read_fields(const json& j)
{
	json f = j.contains("fields") ? j["fields"] : json::object();
	title = f.value("summary", "?");
	status = f.value("status", json::object()).value("name", "?");
	type = f.value("issuetype", json::object()).value("name", "?");
	project = f.value("project", json::object()).value("key", "");
	created = f.value("created", "");
	updated = f.value("updated", "");

	json assignee = f.value("assignee", json());
	if(assignee.is_object())
	{
		assignee_id = assignee.value("accountId", "");
		assignee_name = assignee.value("name", "");
		assignee_display = assignee.value("displayName", assignee_name.empty() ? "?" : assignee_name);
	}
}

// everything a search hit has is read by the base; this adds what only the
// ticket itself sends
inline Issue::Issue(Jira& from, const json& j) : IssueRef(from, j)
{
	json f = j.contains("fields") ? j["fields"] : json::object();
	if(f.contains("description") && f["description"].is_string())
		description = f["description"].get<std::string>();

	for(json& att : f.value("attachment", json::array()))
		if(att.is_object())
			attachments.push_back(Attachment{
				att.value("id", ""), jiracpp_utils::sanitize_name(att.value("filename", "")),
				att.value("content", ""), att.value("size", 0LL)});

	for(json& link : f.value("issuelinks", json::array()))
		if(link.is_object())
		{
			json t = link.value("type", json::object());
			std::string type_name = t.value("name", "");
			std::string inward = t.value("inward", "");
			std::string outward = t.value("outward", "");
			for(const char* side : { "outwardIssue", "inwardIssue" })
				if(link.contains(side) && link[side].is_object())
					links.push_back(Link{
						type_name, inward, outward,
						link[side].value("key", ""),
						link[side].value("fields", json::object()).value("summary", "")});
		}

	// the inline comment block.  An answer with no such block -- a search hit, or
	// a fields list without comment -- leaves comments empty and comments_total
	// at -1, which is "we were not told", not "this ticket is quiet".
	if(f.contains("comment") && f["comment"].is_object())
	{
		const json& block = f["comment"];
		if(block.contains("total") && block["total"].is_number_integer())
			comments_total = block["total"].get<long>();
		if(block.contains("comments") && block["comments"].is_array())
			for(const json& one : block["comments"])
			{
				if(!one.is_object())
					continue;
				Comment c;
				c.id = one.value("id", "");
				c.created = one.value("created", "");
				c.updated = one.value("updated", "");
				if(one.contains("body") && one["body"].is_string())
					c.body = one["body"].get<std::string>();
				// Cloud names the writer by accountId, a Server by login name, and
				// displayName is the one thing both have -- the same spread the
				// assignee fields cover above.
				json who = one.contains("author") ? one["author"] : json();
				if(who.is_object())
				{
					c.author_id = who.value("accountId", "");
					c.author_name = who.value("name", "");
					c.author_display = who.value("displayName", c.author_name);
				}
				comments.push_back(c);
			}
	}
}

// a value *inside* a JQL query: Jira's rule -- wrap it in " and double any "
// inside.  Worth doing once here: quoting is where a generated query breaks.
inline std::string jql_quote(std::string s)
{
	std::string out = "\"";
	for(char c : s)
		out += c == '"' ? "\"\"" : std::string(1, c);
	return out + "\"";
}

inline Jira::Reply Jira::get(std::string path)
{
	return jiracpp_utils::as_reply(client_for(url)->Get(path));
}

inline Jira::Reply Jira::post(std::string path, std::string body, std::string content_type)
{
	return jiracpp_utils::as_reply(client_for(url)->Post(path, body.c_str(), body.size(), content_type));
}

inline Jira::Reply Jira::put(std::string path, std::string body, std::string content_type)
{
	return jiracpp_utils::as_reply(client_for(url)->Put(path, body.c_str(), body.size(), content_type));
}

inline std::string Jira::err_text(Reply r)
{
	using namespace std;
	vector<string> parts;
	try
	{
		json j = json::parse(r.body);
		if(j.contains("errorMessages"))
			for(json& m : j["errorMessages"])
				parts.push_back(m.get<string>());
		if(j.contains("errors"))
			for(auto& e : j["errors"].items())
				parts.push_back(e.key() + ": " + e.value().get<string>());
		for(const char* key : { "message", "developerMessage" })
			if(j.contains(key) && j[key].is_string())
				parts.push_back(j[key].get<string>());
	}
	catch(...) {}
	if(!parts.empty())
	{
		string text = parts[0];
		for(size_t i = 1; i < parts.size(); ++i)
			text += " | " + parts[i];
		return text;
	}
	if(!r.body.empty())
		return r.body.substr(0, 200);
	return "no message";
}

inline void Issue::assign(std::string_view user_id)
{
	using namespace std;
	Jira::Reply r = jira.put("/rest/api/2/issue/" + key + "/assignee",
		json{{ "accountId", user_id }}.dump(), "application/json");
	if(r.status / 100 != 2)
		throw runtime_error("assign: " + key + " -> " + string(user_id) + ": HTTP " +
			to_string(r.status) + " " + jira.err_text(r));
	assignee_id = user_id;
	// the name that goes with the new id we do not know, and the one we have is
	// somebody else's now -- an empty display beats a wrong one
	assignee_name.clear();
	assignee_display.clear();
}

// accountId null is the unassign; the deprecated name null is kept for the
// Server versions that still read it (Cloud ignores it).
inline void Issue::unassign()
{
	using namespace std;
	Jira::Reply r = jira.put("/rest/api/2/issue/" + key + "/assignee",
		json{{ "accountId", nullptr }, { "name", nullptr }}.dump(), "application/json");
	if(r.status / 100 != 2)
		throw runtime_error("unassign: " + key + ": HTTP " + to_string(r.status) + " " +
			jira.err_text(r));
	assignee_id.clear();
	assignee_name.clear();
	assignee_display.clear();
}

inline void Issue::set_field(std::string field, const json& value)
{
	using namespace std;
	json body;
	body["fields"][field] = value;
	Jira::Reply r = jira.put("/rest/api/2/issue/" + key, body.dump());
	if(r.status / 100 != 2)
		throw runtime_error("field " + field + ": " + key + ": HTTP " + to_string(r.status) +
			" " + jira.err_text(r));

	// read it back: asking for the one field keeps it cheap whatever the ticket
	// carries, and it is the only way to know what the 2xx means
	Jira::Reply back = jira.get("/rest/api/2/issue/" + key + "?fields=" + field);
	if(back.status / 100 != 2)
		throw runtime_error("field " + field + ": cannot check " + key + ": HTTP " +
			to_string(back.status));

	json got;
	try
	{
		got = json::parse(back.body).value("fields", json::object()).value(field, json());
	}
	catch(exception& e)
	{
		throw runtime_error("field " + field + ": cannot read " + key + " back: " + e.what());
	}

	if(!jiracpp_utils::field_took(got, value))
		throw runtime_error("field " + field + ": " + key + ": accepted, but the field says " +
			(got.is_null() ? "nothing" : got.dump()));

	if(raw.contains("fields"))
		raw["fields"][field] = got;
}


// Jira answers with the comment it created; its id is what delete/edit need.
// A plain string body is wiki markup on Server, markdown on Cloud.
inline std::string Issue::comment(std::string text)
{
	using namespace std;
	Jira::Reply r = jira.post("/rest/api/2/issue/" + key + "/comment",
		json{{ "body", text }}.dump());
	if(r.status / 100 != 2)
		throw runtime_error("comment: " + key + ": HTTP " + to_string(r.status) +
			" " + jira.err_text(r));
	try { return json::parse(r.body).value("id", ""); } catch(...) { return ""; }
}

inline httplib::Client* Jira::client_for(std::string full_url)
{
	using namespace std;
	string base = jiracpp_utils::base_of(full_url);
	auto it = clients.find(base);
	if(it != clients.end())
		return it->second.get();

	auto cli = make_unique<httplib::Client>(base);
	cli->set_connection_timeout(30, 0);
	cli->set_read_timeout(3600, 0);
	cli->set_write_timeout(3600, 0);
	// attachment downloads come back as 303 See Other -> the real storage;
	// follow them (credentials are stripped on cross-host hops for us)
	cli->set_follow_location(true);
	if(insecure)
		cli->enable_server_certificate_verification(false);
	switch(mode)
	{
		case BASIC_EMAIL: cli->set_basic_auth(email, token); break;
		case BASIC_USER:  cli->set_basic_auth(user, token);  break;
		case BASIC_GUESS: cli->set_basic_auth("api-token", token); break;
		case BEARER:      cli->set_bearer_token_auth(token); break;
		default: break;
	}
	clients[base] = move(cli);
	return clients[base].get();
}

inline bool Jira::move_file(std::string from, std::string to)
{
	std::error_code ec;
	fs::rename(from, to, ec);
	return !ec;
}

inline Jira::Download Jira::download_attachment(const Attachment& att, std::string out)
{
	return download(att.content, out, att.size);
}

inline Jira::Download Jira::download(std::string raw_url, std::string out, long long want)
{
	using namespace std;
	using namespace jiracpp_utils;

	Download d;
	d.want = want;

	// Jira hands out raw spaces / control characters in some content URLs
	string u;
	for(char c : raw_url)
	{
		if(c == ' ') u += "%20";
		else if(c != '\r' && c != '\n' && c != '\t')
			u += c;
	}

	// an absolute URL -- content links are, and they are not always on the host
	// the api is on -- or a path on this instance
	bool absolute = u.compare(0, 4, "http") == 0;
	if(u.empty() || (!absolute && u[0] != '/'))
	{
		d.no_url = true;
		return d;
	}

	fs::path part = out;
	part += ".part";

	for(int attempt = 0; ; ++attempt)
	{
		long long part_size = file_bytes(part.string());

		httplib::Headers headers = { { "X-Atlassian-Token", "no-check" } };
		if(part_size > 0)
			headers.emplace("Range", "bytes=" + to_string(part_size) + "-");

		int status = 0;
		string err_body;
		ofstream f;

		auto handler = [&](const httplib::Response& res) -> bool
		{
			status = res.status;
			// 206: the Range was honoured, append to the part
			// 200: it was ignored, start over from scratch
			f.open(part, ios::binary | ios::out | (res.status == 206 ? ios::app : ios::trunc));
			return true;	// even errors: collect the body for the error text
		};
		auto receiver = [&](const char* data, size_t len) -> bool
		{
			if(f.is_open())
			{
				f.write(data, (streamsize)len);
				return true;
			}
			if(err_body.size() < 4096)
				err_body.append(data, min(len, (size_t)(4096 - err_body.size())));
			return true;
		};

		client_for(absolute ? u : url)->Get(absolute ? path_of(u) : u, headers, handler, receiver);
		f.close();

		// a Range we outgrew / a corrupted part: drop it and retry once
		if(status == 416 && part_size > 0 && attempt == 0)
		{
			fs::remove(part);
			continue;
		}

		d.status = status;
		if(status / 100 != 2)
		{
			fs::remove(part);
			d.error = err_text({ status, err_body });
			return d;
		}

		d.got = file_bytes(part.string());
		if(d.got == 0)
		{
			fs::remove(part);
			return d;
		}

		// an HTML page instead of a file (token rejected / SSO redirect?)
		ifstream head(part, ios::binary);
		string first(4096, '\0');
		head.read(&first[0], (streamsize)first.size());
		first.resize((size_t)head.gcount());
		static const regex html_re("<!doctype\\s+html|<html\\s*>", regex::ECMAScript | regex::icase);
		if(regex_search(first, html_re))
		{
			d.html = true;
			d.got = 0;
			fs::remove(part);
			return d;
		}

		// a truncated / broken download: delete it, so a re-run redoes it
		if(want > 0 && d.got != want)
		{
			fs::remove(part);
			return d;
		}

		if(!move_file(part.string(), out))
			throw runtime_error("cannot move " + part.filename().string() + " into place");
		d.done = true;
		return d;
	}
}

// probe what the instance accepts, in the most likely order: a Server PAT wants
// Bearer, a Cloud API token wants Basic email:token.
inline bool Jira::probe()
{
	using namespace std;
	using namespace jiracpp_utils;

	vector<pair<Mode, string>> tries;
	if(!email.empty()) tries.push_back({ BASIC_EMAIL, "email" });
	if(!user.empty())  tries.push_back({ BASIC_USER, "user" });
	tries.push_back({ BEARER, "bearer" });
	if(email.empty() && user.empty()) tries.push_back({ BASIC_GUESS, "guess" });

	for(pair<Mode, string>& t : tries)
	{
		mode = t.first;
		clients.clear();	// the clients cache the auth, rebuild them
		for(string ep : { "/rest/api/2/myself", "/rest/api/3/myself" })
		{
			Reply r = get(ep);
			bool good = r.status / 100 == 2;
			log("auth '" + t.second + "' via " + ep + " -> HTTP " + to_string(r.status));
			if(good)
			{
				try
				{
					json j = json::parse(r.body);
					me_name = j.value("name", "");
					me_id = j.value("accountId", "");
					me_display = j.contains("displayName") && j["displayName"].is_string()
						? j["displayName"].get<string>() : (me_name.empty() ? "?" : me_name);
				}
				catch(...) {}
				mode_name = t.second;
				log("authenticated as " + me_display +
					(me_name.empty() ? "" : " (" + me_name + ")") +
					(me_id.empty() ? "" : " [" + me_id + "]") +
					" -- auth: " + mode_name);
				return true;
			}
			// 401/403 = wrong credentials: the api version does not matter
			if(r.status == 401 || r.status == 403)
				break;
		}
	}
	mode = NONE;
	mode_name.clear();
	clients.clear();
	string tried;
	for(pair<Mode, string>& t : tries)
	{
		if(!tried.empty()) tried += " ";
		tried += t.second;
	}
	log("authentication failed (tried: " + tried + ") -- check the token / --email / --user");
	return false;
}

// the whole ticket: fields, attachments, links, description
inline Issue Jira::fetch(std::string key)
{
	using namespace std;
	Reply r = get("/rest/api/2/issue/" + key + "?fields=" + jiracpp_utils::ISSUE_FIELDS);

	if(r.status / 100 != 2)
		throw runtime_error("HTTP " + to_string(r.status) + " " + err_text(r));

	json j;
	try { j = json::parse(r.body); } catch(...) {}
	if(!j.is_object())
		throw runtime_error("unexpected JSON from " + url + " (wrong /rest/api version?)");

	return Issue(*this, j);
}

inline Issue IssueRef::fetch() const { return jira.fetch(key); }

inline Jira::Search Jira::search(std::string jql, long long limit, std::string fields)
{
	using namespace std;
	using namespace jiracpp_utils;

	Search found;
	string token;

	for(int page = 0; page < SEARCH_MAX_PAGES; ++page)
	{
		string path = "/rest/api/3/search/jql?jql=" + url_encode(jql)
			+ "&maxResults=" + to_string(SEARCH_PAGE)
			+ "&fields=" + url_encode(fields);
		if(!token.empty())
			path += "&nextPageToken=" + url_encode(token);

		Reply r = get(path);
		if(r.status / 100 != 2)
			throw runtime_error("search: HTTP " + to_string(r.status) + " " + err_text(r)
				+ (r.status == 404
					? "  (no /rest/api/3/search/jql here: Jira Server has no JQL search endpoint)"
					: ""));

		json j;
		try { j = json::parse(r.body); } catch(...) {}
		if(!j.is_object() || !j.contains("issues") || !j["issues"].is_array())
			throw runtime_error("search: unexpected JSON from " + url + " (not a search answer?)");

		if(found.total < 0 && j.contains("total") && j["total"].is_number())
			found.total = j["total"].get<long long>();

		for(json& hit : j["issues"])
		{
			if(limit > 0 && (long long)found.issues.size() >= limit)
			{
				found.truncated = true;	// what was asked for, and no more
				return found;
			}
			found.issues.push_back(IssueRef(*this, hit));
		}

		// the cursor is the whole idea: isLast says we are done, and an answer
		// that gave no token is done whatever it says
		bool last = true;
		if(j.contains("isLast") && j["isLast"].is_boolean())
			last = j["isLast"].get<bool>();
		if(last)
			return found;
		token = j.value("nextPageToken", "");
		if(token.empty())
			return found;
	}

	found.truncated = true;	// SEARCH_MAX_PAGES of them: stop, and say so
	return found;
}
