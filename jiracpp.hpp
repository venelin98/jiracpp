// jiracpp.hpp -- a Jira REST wrapper in one header (httplib + nlohmann/json, -lssl -lcrypto)
//
// SPDX-FileCopyrightText: 2026 Venelin Dechkov
//
// SPDX-License-Identifier: MIT

#pragma once

// https is not optional: set before the httplib include, so include this header first
#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
#define CPPHTTPLIB_OPENSSL_SUPPORT 1
#endif

#include "httplib.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <regex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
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

// A link to another issue
struct Link
{
	std::string type;	// link type name, e.g. "Resolves"
	std::string inward, outward;	// link verbs, e.g. "resolved by" / "resolves"
	std::string key;	// key of the linked issue
	std::string summary;	// summary of the linked issue
};

// Comment on an issue
struct Comment
{
	std::string id;
	std::string author_id, author_name, author_display;	// as the assignee fields
	std::string created, updated;
	std::string body;
};

// what a project's issue type will take, and what it demands: the create screen
struct FieldSpec
{
	std::string key;		// what the write calls it: "summary", "customfield_10010"
	std::string name;		// what a person calls it
	std::string type;		// the class of the value: "string", "array", "number"...
	bool required = false;	// the create screen will not do without it
	json default_value;		// null when the screen offers none
	json allowed;			// the values it takes, as the instance spells them
	json raw;			// the entry as it came: schema.system, autoCompleteUrl, ...
};

// Transition: one move a ticket is allowed to make right now
struct Transition
{
	std::string id;		// as the instance numbers it
	std::string name;		// what the instance calls the move ("Done", "Start Progress")
	std::string to;		// the status it lands on ("" when it does not say)
	std::string to_category;	// that status's group as the instance spells it -- done, and
					// new/to_do or indeterminate/in_progress
};

// what we ask an instance to send back, and how much of it at a time
namespace jiracpp_utils
{
	// SEARCH_FIELDS: what a search asks for
	inline constexpr const char* SEARCH_FIELDS = "summary,status,issuetype,project,assignee,created,updated";

	// ISSUE_FIELDS: what fetch() asks for
	inline constexpr const char* ISSUE_FIELDS
		= "summary,status,project,assignee,issuetype,issuelinks,attachment,created,updated,description,comment,labels";

	// ALL_FIELDS: what clone() reads the source with
	inline constexpr const char* ALL_FIELDS = "*all";

	// search paging: what one ask takes, how many asks we spend
	enum { SEARCH_PAGE = 100, SEARCH_MAX_PAGES = 100 };

	// create_meta paging: the create screen answers its lists paged too
	enum { CREATE_PAGE = 100, CREATE_MAX_PAGES = 20 };

	// download: asks per attachment, the first request counted
	enum { DEFAULT_RETRIES = 3 };
}

class Jira;
class Issue;

// IssueRef: what a search gives per hit
// - enough to name a ticket and pick it
class IssueRef
{
public:
	IssueRef(Jira& from, const json& answer);

	std::string key;	// e.g. DEMO-4271
	std::string summary;	// fields.summary, the ticket's one-liner
	std::string type;	// issuetype name
	std::string status;
	std::string status_category;	// the group the status is in: new / indeterminate /
						// done, or to_do / in_progress / done; "" when
						// the answer had none
	std::string project;
	std::string created, updated;	// Jira's own timestamps, as it prints them
	std::string assignee_id, assignee_name, assignee_display;
	std::vector<std::string> labels;	// as the instance spells them; empty also when not asked for
	json raw;

	// the whole ticket: one request per hit
	Issue fetch() const;

	// the instance this came from
	Jira& jira;

protected:
	// the fields every answer has, a search one included
	void read_fields(const json&);
};

// Issue: the whole ticket, as one answer gave it
// - IssueRef plus what only the ticket sends: description, attachments, links, comments
class Issue : public IssueRef
{
public:
	Issue(Jira& from, const json& answer);

	std::string description;
	std::vector<Attachment> attachments;
	std::vector<Link> links;	// the issuelinks as Jira reports them
	std::vector<Comment> comments;	// what the answer carried, oldest first

	// comments come as one block, and an instance answers it with the first page
	long comments_total = -1;
	bool comments_truncated() const
	{
		return comments_total >= 0 && (long)comments.size() < comments_total;
	}

	// assign the issue to the user with the given account id
	void assign(std::string_view user_id);

	// drop the assignee: Jira wants accountId null, which assign("") is not
	void unassign();

	// set_field: one field by its internal id
	// - written, then read back: a 2xx can write nothing
	void set_field(std::string field, const json& value);

	// transitions: what this instance offers for the ticket, in its order
	std::vector<Transition> transitions();

	// set_status: move the ticket
	// - TO: a status name, or a move id from transitions(); the first move reaching it runs
	// - FIELDS: the screen that move demands; UPDATE: its update block
	// - a comment travels in UPDATE, not in fields
	// - already there: nothing is sent
	// - `status` and `status_category` follow, `raw` does not
	void set_status(std::string_view to, const json& fields = json::object(),
		const json& update = json::object());

	// run_move: set_status's half -- the POST, and our copy of the ticket afterwards
	// - ASKED: what the caller wanted, for the complaint
	// - UPDATE: the update block the move may want (a comment)
	void run_move(const Transition& move, const json& fields, std::string_view asked,
		const json& update = json::object());

	// clone: rebuild this ticket somewhere else
	// - no public API: the Clone button is a private endpoint
	// - source read again with `*all`: the clone carries what the ticket holds now,
	//   not what this copy happens to remember
	// - carried: the CLONE_KEEP list plus every customfield that carries a value,
	//   each exactly as the instance gave it
	// - CHANGED written over them, SUMMARY over everything (an empty one throws)
	// - starts clean: unassigned, no reporter, no history
	// - LINK: a "Cloners" link between the two, the way the UI does
	Issue clone(std::string summary, const json& changed = {}, bool link = true);

	// link: a link to another ticket
	// - this one is the inward side, OTHER the outward one
	// - TYPE: what the instance calls the link type ("Cloners", "Blocks")
	// - which verb lands on which side is the instance's business
	void link(std::string_view other, std::string_view type);

	// upload: a local file as an attachment
	// - the whole file is held in memory on the way out (httplib has no file-backed part)
	// - returns what the instance says it kept; `attachments` holds it too
	std::vector<Attachment> upload(fs::path file);

	// remove: delete the ticket
	// - plain: an instance refuses one that has subtasks
	void remove();

	// comment: add one, get its id ("" when the answer did not say)
	std::string comment(std::string text);

	// delete_comment: by the id comment() gave
	void delete_comment(std::string_view id);

	// labels: no partial update -- a write replaces the whole array
	bool has_label(std::string_view name) const;
	void set_labels(std::vector<std::string> list);
	void add_label(std::string_view name);
	void remove_label(std::string_view name);
};

// ---------------------------------------------------------------- connection --
class Jira
{
public:
	explicit Jira(std::string url_in) : url(std::move(url_in)) {}

	std::string url;
	bool insecure = false;

	// Credentials
	std::string token, email, user;

	// The auth the instance accepted (login), and who it is
	enum Mode { NONE, BASIC_EMAIL, BASIC_USER, BEARER, BASIC_GUESS };
	Mode mode = NONE;
	std::string mode_name;
	std::string me_name, me_id, me_display;

	struct Reply { int status = 0; std::string body; };

	// what a download came back as: read the flags, say it in your own voice
	struct Download
	{
		bool done = false;	// the file is in place and complete
		long long got = 0;	// bytes we now hold towards this file (0 = nothing)
		long long want = 0;	// the size we asked for (0 = we did not know)
		int status = 0;		// HTTP status of the last attempt (0 = no answer)
		std::string error;	// what this answer means, on one line -- for printing
		bool no_url = false;	// nothing was offered to download from
		bool html = false;	// an HTML page came back (SSO / token rejected?)
		bool broke = false;	// cut short, or never answered: <out>.part holds what came
		fs::path out;	// the file this answer is about; <out>.part while incomplete
		int attempts = 0;	// requests spent on it, the first one counted
	};

	// one httplib client per host, built on first use: owning them is why a Jira is not copyable
	std::map<std::string, std::unique_ptr<httplib::Client>> clients;

	Reply get(std::string path);
	Reply post(std::string path, std::string body, std::string content_type = "application/json");
	Reply put(std::string path, std::string body, std::string content_type = "application/json");
	Reply del(std::string path);
	Reply post_multipart(std::string path, httplib::MultipartFormDataItems items,
		httplib::Headers headers);

	// readable error text out of a Jira error body
	std::string err_text(Reply);

	// login: try each auth in turn
	// - fills mode, mode_name and me_*; false when none worked
	bool login();

	// fetch: one issue
	// - FIELDS: every field the wrapper knows about by default
	// - throws on a bad answer
	Issue fetch(std::string key, std::string fields = jiracpp_utils::ISSUE_FIELDS);

	// create: make a ticket
	// - FIELDS: the fields object -- project, issuetype and summary at minimum,
	//   everything else the create screen takes
	// - posted as written: names where the caller wrote names, ids where it wrote ids
	// - the answer names only id/key/self: the Issue is filled from what we sent and
	//   `status` says "?" until a fetch()
	// - a refusal is checked against the create screen and says what it demands
	Issue create(const json& fields);

	// create_meta: what one project + type takes, and what it demands
	// - TYPE: its name or its id
	// - the paged pair: `createmeta/<project>/issuetypes`, then `.../issuetypes/<type id>`
	std::vector<FieldSpec> create_meta(std::string_view project, std::string_view type);

	// search: a JQL query, paged for you
	// - total: what the instance says, -1 when it would not say
	struct Search
	{
		std::vector<IssueRef> issues;
		long long total = -1;
		bool truncated = false;
	};
	Search search(std::string jql, long long limit = 0, std::string fields = jiracpp_utils::SEARCH_FIELDS);

	// download_attachment: one attachment to a local file
	// - asked for again while the answer looks like an accident
	Download download_attachment(const Attachment&, fs::path out,
		int retries = jiracpp_utils::DEFAULT_RETRIES);

	// download: any file the instance serves
	// - the bytes land in <out>.part, a whole file is renamed to <out>
	Download download(std::string url, fs::path out, long long want = 0);

	// rename into place: false leaves the part file for the next run
	static bool move_file(const fs::path& from, const fs::path& to);

	httplib::Client* client_for(std::string full_url);
};

// ------------------------------------------------------------------ plumbing --
// not for callers: what the classes use among themselves
namespace jiracpp_utils
{
	// an answer with a status, or status 0 when the connection never got one
	inline Jira::Reply as_reply(const httplib::Result& res)
	{
		if(!res)
			return {};
		return { res->status, res->body };
	}

	// the wrapper's own words: plain text on stderr, indented two spaces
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

	// bytes in a file, 0 when there is no such file
	inline long long file_bytes(const fs::path& p)
	{
		std::error_code ec;
		std::uintmax_t n = fs::file_size(p, ec);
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

	// a value going into a query string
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
	// field_took: was the field successfully written
	// - got: what is actually there
	// - want: what we expect
	inline bool field_took(const json& got, const json& want)
	{
		if(want.is_object())
		{
			if(!got.is_object())
				return false;
			for(const auto& kv : want.items())
				if(!got.contains(kv.key()) || !field_took(got[kv.key()], kv.value()))
					return false;
			return true;
		}
		if(want.is_array())
		{
			if(!got.is_array())
				return false;
			for(const json& w : want)
			{
				bool found = false;
				for(const json& g : got)
					if(field_took(g, w))
					{
						found = true;
						break;
					}
				if(!found)
					return false;
			}
			return true;
		}
		return got == want;
	}

	// fields_of: get "fields" value of a json
	inline json fields_of(const json& j)
	{
		json f = j.is_object() ? j.value("fields", json()) : json();
		return f.is_object() ? f : json::object();
	}

	// is_html: is the string an HTML page
	inline bool is_html(const std::string& body)
	{
		static const std::regex re("^\\s*(<!doctype\\s+html|<html[\\s>])",
			std::regex::ECMAScript | std::regex::icase);
		return std::regex_search(body, re);
	}

	// a label list out of an answer, in the order the instance gave it
	inline std::vector<std::string> labels_of(const json& fields)
	{
		std::vector<std::string> out;
		for(const json& l : fields.value("labels", json::array()))
		{
			if(l.is_string())
				out.push_back(l.get<std::string>());
			else if(l.is_object() && l.value("name", "") != "")
				out.push_back(l.value("name", ""));
		}
		return out;
	}

	// the same words ignoring case, as Jira matches a label, a status, a transition
	inline bool same_word(std::string_view a, std::string_view b)
	{
		if(a.size() != b.size())
			return false;
		for(size_t i = 0; i < a.size(); ++i)
			if(std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i]))
				return false;
		return true;
	}

	inline bool label_same(std::string_view a, std::string_view b)
	{
		return same_word(a, b);
	}

	// text_of: get string value of a json, "" when none
	inline std::string text_of(const json& o, std::string_view key)
	{
		if(!o.is_object())
			return {};
		auto it = o.find(std::string(key));
		if(it == o.end())
			return {};
		return it->is_string() ? it->get<std::string>() : (it->is_number() ? it->dump() : std::string());
	}

	// the moves on offer in one line, for a complaint about a move to name them
	inline std::string transition_list(const std::vector<Transition>& moves)
	{
		std::string out;
		for(const Transition& t : moves)
		{
			if(!out.empty()) out += " | ";
			out += (t.to.empty() ? "?" : t.to) + " by " + (t.name.empty() ? t.id : t.name)
				+ " (id " + t.id + ")";
		}
		return out;
	}

	// CLONE_KEEP: what a clone carries over
	inline const char* const CLONE_KEEP[]
		= { "description", "environment", "labels", "components", "versions", "fixVersions",
			"duedate", "priority", "parent", "security" };

	// clone_fields: CLONE_KEEP plus every customfield that has a value, each as the instance gave it
	inline json clone_fields(const json& fields)
	{
		json out = json::object();
		if(!fields.is_object())
			return out;
		for(const char* k : CLONE_KEEP)
			if(!fields.value(k, json()).is_null())
				out[k] = fields[k];
		for(const auto& kv : fields.items())
			if(kv.key().compare(0, 12, "customfield_") == 0 && !kv.value().is_null())
				out[kv.key()] = kv.value();
		return out;
	}

	// listed: the paged list of an answer, under FIRST or under "values"
	inline json listed(const json& j, std::string_view first)
	{
		if(!j.is_object())
			return json::array();
		for(std::string_view k : { first, std::string_view("values") })
			if(j.contains(std::string(k)) && j[std::string(k)].is_array())
				return j[std::string(k)];
		return json::array();
	}

	// how many entries the instance says it has (-1 when it would not say)
	inline long listed_total(const json& j)
	{
		return j.is_object() && j.contains("total") && j["total"].is_number()
			? j["total"].get<long>() : -1;
	}

	// named: however a create named a project or a type: "DEMO", {"key":"DEMO"}, {"id":"10000"}
	inline std::string named(const json& v, std::string_view first)
	{
		if(v.is_string())
			return v.get<std::string>();
		if(v.is_number())
			return v.dump();
		std::string out = text_of(v, first);
		return out.empty() ? text_of(v, "id") : out;
	}

	// create_hint: what the create screen demands and the POST did not send
	inline std::string create_hint(Jira& jira, const json& fields)
	{
		if(!fields.contains("project") || !fields.contains("issuetype"))
			return "";	// not enough here to know whose screen to ask
		std::vector<FieldSpec> screen
			= jira.create_meta(named(fields["project"], "key"), named(fields["issuetype"], "name"));

		std::string out;
		for(const FieldSpec& f : screen)
			// the reporter is the writer, and the instance fills it in
			if(f.required && f.key != "reporter" && !fields.contains(f.key) && f.default_value.is_null())
				out += (out.empty() ? "" : ", ") + f.name + " (" + f.key + ")";
		return out.empty() ? "" : " -- the create screen demands: " + out;
	}

	// worth asking again: a cut transfer, a 5xx, or a whole answer of the wrong size
	inline bool worth_asking(const Jira::Download& d)
	{
		if(d.no_url || d.html)
			return false;
		if(d.broke || d.status >= 500)
			return true;
		return d.status / 100 == 2;	// whole but of the wrong size, or no bytes at all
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
	json f = jiracpp_utils::fields_of(j);
	summary = f.value("summary", "?");
	status = f.value("status", json::object()).value("name", "?");
	status_category = jiracpp_utils::text_of(
		f.value("status", json::object()).value("statusCategory", json::object()), "key");
	type = f.value("issuetype", json::object()).value("name", "?");
	project = f.value("project", json::object()).value("key", "");
	created = f.value("created", "");
	updated = f.value("updated", "");

	labels = jiracpp_utils::labels_of(f);

	json assignee = f.value("assignee", json());
	if(assignee.is_object())
	{
		assignee_id = assignee.value("accountId", "");
		assignee_name = assignee.value("name", "");
		assignee_display = assignee.value("displayName", assignee_name.empty() ? "?" : assignee_name);
	}
}

// the base read what a search hit has; this adds what only the ticket sends
inline Issue::Issue(Jira& from, const json& j) : IssueRef(from, j)
{
	json f = jiracpp_utils::fields_of(j);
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
						jiracpp_utils::fields_of(link[side]).value("summary", "")});
		}

	// no block at all leaves comments_total at -1: we were not told, not that it is quiet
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
				// Cloud names the writer by accountId, a Server by login name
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

// a value *inside* a JQL query: wrap it in " and double any " inside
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

inline Jira::Reply Jira::del(std::string path)
{
	return jiracpp_utils::as_reply(client_for(url)->Delete(path));
}

inline Jira::Reply Jira::post_multipart(std::string path, httplib::MultipartFormDataItems items,
	httplib::Headers headers)
{
	return jiracpp_utils::as_reply(client_for(url)->Post(path, headers, items));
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

	// the name for the new id we do not know, and the old one is somebody else's now
	assignee_name.clear();
	assignee_display.clear();
}

// accountId null is the unassign; name null is kept for the Servers that read it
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

	// read it back: the only way to know what the 2xx meant
	Jira::Reply back = jira.get("/rest/api/2/issue/" + key + "?fields=" + field);
	if(back.status / 100 != 2)
		throw runtime_error("field " + field + ": cannot check " + key + ": HTTP " +
			to_string(back.status));

	json got;
	try
	{
		got = jiracpp_utils::fields_of(json::parse(back.body)).value(field, json());
	}
	catch(exception& e)
	{
		throw runtime_error("field " + field + ": cannot read " + key + " back: " + e.what());
	}

	if(!jiracpp_utils::field_took(got, value))
		throw runtime_error("field " + field + ": " + key + ": accepted, but the field says " +
			(got.is_null() ? "nothing" : got.dump()));

	// keep our copy in step with the instance
	if(!raw.contains("fields") || !raw["fields"].is_object())
		raw["fields"] = json::object();
	raw["fields"][field] = got;
}


// which moves exist is the instance's business: ask it
inline std::vector<Transition> Issue::transitions()
{
	using namespace std;
	Jira::Reply r = jira.get("/rest/api/2/issue/" + key + "/transitions");
	if(r.status / 100 != 2)
		throw runtime_error("transitions: " + key + ": HTTP " + to_string(r.status) +
			" " + jira.err_text(r));

	json j;
	try { j = json::parse(r.body); } catch(...) {}
	vector<Transition> out;
	for(const json& t : j.is_object() ? j.value("transitions", json::array()) : json::array())
	{
		if(!t.is_object())
			continue;
		Transition tr;
		tr.id = jiracpp_utils::text_of(t, "id");
		tr.name = jiracpp_utils::text_of(t, "name");
		// a current instance names the destination and says what group it is in;
		// an older one only names the move
		if(t.contains("to") && t["to"].is_object())
		{
			tr.to = jiracpp_utils::text_of(t["to"], "name");
			tr.to_category = jiracpp_utils::text_of(
				t["to"].value("statusCategory", json::object()), "key");
		}
		if(!tr.id.empty() || !tr.name.empty())
			out.push_back(tr);
	}
	return out;
}

inline void Issue::set_status(std::string_view to, const json& fields, const json& update)
{
	using namespace std;
	if(to.empty())
		throw runtime_error("status: " + key + ": an empty status is not a status");
	if(jiracpp_utils::same_word(status, to))
		return;	// it says that already, under any spelling

	vector<Transition> offered = transitions();
	const Transition* move = nullptr;
	for(const Transition& t : offered)
		if(jiracpp_utils::same_word(t.to, to) || t.id == to)
		{
			move = &t;
			break;	// several moves can reach one status; the instance's order chooses
		}
	if(!move)
		throw runtime_error("status: " + key + ": nothing here reaches '" + string(to) + "'"
			+ (offered.empty() ? ": the instance offered no moves at all"
				: "; it offers: " + jiracpp_utils::transition_list(offered)));
	run_move(*move, fields, to, update);
}

// the move itself: its id, the screen beside it, and what the ticket is afterwards
inline void Issue::run_move(const Transition& move, const json& fields, std::string_view asked,
	const json& update)
{
	using namespace std;
	json body;
	body["transition"]["id"] = move.id;
	if(fields.is_object() && !fields.empty())
		body["fields"] = fields;	// the screen a move can demand
	if(update.is_object() && !update.empty())
		body["update"] = update;	// a comment and the like travel in the update block
	Jira::Reply r = jira.post("/rest/api/2/issue/" + key + "/transitions", body.dump());
	if(r.status / 100 != 2)
		throw runtime_error("status: " + key + " '" + (move.name.empty() ? move.id : move.name) +
			"' -> " + string(asked) + ": HTTP " + to_string(r.status) + " " + jira.err_text(r));

	string now = move.to, group = move.to_category;
	if(now.empty())
	{
		Jira::Reply back = jira.get("/rest/api/2/issue/" + key + "?fields=status");
		if(back.status / 100 == 2)
		{
			json got;
			try { got = jiracpp_utils::fields_of(json::parse(back.body)); } catch(...) {}
			json st = got.value("status", json::object());
			now = jiracpp_utils::text_of(st, "name");
			group = jiracpp_utils::text_of(st.value("statusCategory", json::object()), "key");
		}
		if(now.empty())
		{
			jiracpp_utils::log("status: " + key + ": the move was made, but the instance "
				"would not say what the ticket is now");
			now = string(asked);	// the word we were asked with
		}
	}
	status = now;
	status_category = group;	// empty when this instance does not say it
}

inline bool Issue::has_label(std::string_view name) const
{
	for(std::string l : labels)
		if(jiracpp_utils::label_same(l, name))
			return true;
	return false;
}

// the whole list, written at once; an empty label is refused here rather than sent
inline void Issue::set_labels(std::vector<std::string> list)
{
	using namespace std;
	for(const string& l : list)
		if(l.empty())
			throw runtime_error("labels: " + key + ": an empty label is not a label");

	json want = json::array();
	for(const string& l : list)
		want.push_back(l);
	set_field("labels", want);

	// what the instance kept, not what we asked it to keep
	labels = jiracpp_utils::labels_of(jiracpp_utils::fields_of(raw));
}

// no request when the label is already there, under any spelling
inline void Issue::add_label(std::string_view name)
{
	using namespace std;
	if(name.empty())
		throw runtime_error("labels: " + key + ": an empty label is not a label");
	if(has_label(name))
		return;
	vector<string> next = labels;
	next.emplace_back(name);
	set_labels(next);
}

inline void Issue::remove_label(std::string_view name)
{
	using namespace std;
	vector<string> next;
	for(const string& l : labels)
		if(!jiracpp_utils::label_same(l, name))
			next.push_back(l);
	if(next.size() == labels.size())
		return;	// it was not there, under any spelling: nothing to write
	set_labels(next);
}


// the id Jira gave the comment is what delete and edit need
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

inline void Issue::delete_comment(std::string_view id)
{
	using namespace std;
	if(id.empty())
		throw runtime_error("delete_comment: " + key + ": no comment id");
	Jira::Reply r = jira.del("/rest/api/2/issue/" + key + "/comment/" + string(id));
	if(r.status / 100 != 2)
		throw runtime_error("delete_comment: " + key + ": HTTP " + to_string(r.status) +
			" " + jira.err_text(r));
	comments.erase(std::remove_if(comments.begin(), comments.end(),
		[&](const Comment& c) { return c.id == id; }), comments.end());
}

// clone: read the source whole, repost the half a clone may have
inline Issue Issue::clone(std::string summary, const json& changed, bool link)
{
	using namespace std;
	using namespace jiracpp_utils;

	json src = jiracpp_utils::fields_of(jira.fetch(key, ALL_FIELDS).raw);
	json fields = clone_fields(src);

	// the source's own project and type, spelled the way a create likes them
	// - CHANGED wins when it moves the clone elsewhere
	json project = src.value("project", json::object()), type = src.value("issuetype", json::object());
	if(text_of(project, "key") != "")
		fields["project"] = json{{ "key", text_of(project, "key") }};
	else if(text_of(project, "id") != "")
		fields["project"] = json{{ "id", text_of(project, "id") }};
	if(text_of(type, "name") != "")
		fields["issuetype"] = json{{ "name", text_of(type, "name") }};
	else if(text_of(type, "id") != "")
		fields["issuetype"] = json{{ "id", text_of(type, "id") }};

	for(const auto& kv : changed.items())
		fields[kv.key()] = kv.value();
	fields["summary"] = summary;

	if(summary.empty())
		throw runtime_error("clone: " + key + ": a clone needs its own summary");

	Issue made = jira.create(fields);
	if(link)
		made.link(key, "Cloners");	// the new one is cloned by this one; this one clones it
	return made;
}

inline void Issue::link(std::string_view other, std::string_view type)
{
	using namespace std;
	if(other.empty() || type.empty())
		throw runtime_error("link: " + key + ": needs the other ticket and what the instance "
			"calls the link type");
	Jira::Reply r = jira.post("/rest/api/2/issueLink",
		json{ { "type", {{ "name", type }} },
			{ "inwardIssue", {{ "key", key }} },
			{ "outwardIssue", {{ "key", other }} } }.dump());
	if(r.status / 100 != 2)
		throw runtime_error("link: " + key + " -- " + string(type) + " -- " + string(other)
			+ ": HTTP " + to_string(r.status) + " " + jira.err_text(r));
}

inline std::vector<Attachment> Issue::upload(fs::path file)
{
	using namespace std;
	using namespace jiracpp_utils;

	ifstream f(file, ios::binary);
	if(!f)
		throw runtime_error("upload: " + key + ": cannot read " + file.string());
	string bytes((istreambuf_iterator<char>(f)), istreambuf_iterator<char>());
	f.close();

	httplib::MultipartFormDataItems items
		= { { "file", bytes, file.filename().string(), "application/octet-stream" } };
	Jira::Reply r = jira.post_multipart("/rest/api/2/issue/" + key + "/attachments", items,
		{ { "X-Atlassian-Token", "no-check" } });
	if(r.status / 100 != 2)
		throw runtime_error("upload: " + key + ": " + file.filename().string() + ": HTTP "
			+ to_string(r.status) + " " + jira.err_text(r));

	json j;
	try { j = json::parse(r.body); } catch(...) {}
	vector<Attachment> out;
	for(const json& a : j.value("attached", json::array()))
		if(a.is_object())
		{
			Attachment att{ a.value("id", ""), sanitize_name(a.value("filename", "")),
				a.value("content", ""), a.value("size", 0LL) };
			attachments.push_back(att);	// keep our copy in step with the instance
			out.push_back(att);
		}
	return out;
}

inline void Issue::remove()
{
	using namespace std;
	Jira::Reply r = jira.del("/rest/api/2/issue/" + key);
	if(r.status / 100 != 2)
		throw runtime_error("remove: " + key + ": HTTP " + to_string(r.status) + " "
			+ jira.err_text(r));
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
	// attachments come back as 303 to the real storage: follow, credentials stripped on the hop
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

inline bool Jira::move_file(const fs::path& from, const fs::path& to)
{
	std::error_code ec;
	fs::rename(from, to, ec);
	return !ec;
}

inline Jira::Download Jira::download_attachment(const Attachment& att, fs::path out,
	int retries)
{
	using namespace std;
	using namespace jiracpp_utils;

	Download d;
	for(int ask = 1; ; ++ask)
	{
		d = download(att.content, out, att.size);
		d.attempts = ask;
		if(d.done || !worth_asking(d) || ask == retries)
			break;
		// said out loud before asking again
		log(att.name + ": " + d.error + " -- asked " + to_string(ask) + " of " +
			to_string(retries) + ", asking again");
		// one second per ask already spent
		std::this_thread::sleep_for(std::chrono::seconds(ask));
	}

	return d;
}

inline Jira::Download Jira::download(std::string raw_url, fs::path out, long long want)
{
	using namespace std;
	using namespace jiracpp_utils;

	Download d;
	d.out = out;
	d.attempts = 1;	// this call is one ask; download_attachment() counts its own
	d.want = want;

	// Jira hands out raw spaces / control characters in some content URLs
	string u;
	for(char c : raw_url)
	{
		if(c == ' ') u += "%20";
		else if(c != '\r' && c != '\n' && c != '\t')
			u += c;
	}

	// an absolute URL -- content links are, and not always on the api's host -- or a path
	bool absolute = u.compare(0, 4, "http") == 0;
	if(u.empty() || (!absolute && u[0] != '/'))
	{
		d.no_url = true;
		d.error = "no download URL offered";
		return d;
	}

	fs::path part = out;
	part += ".part";

	for(int attempt = 0; ; ++attempt)
	{
		long long part_size = file_bytes(part);

		httplib::Headers headers = { { "X-Atlassian-Token", "no-check" } };
		if(part_size > 0)
			headers.emplace("Range", "bytes=" + to_string(part_size) + "-");

		int status = 0;
		long long claimed = -1;	// what this answer said it would send (-1: it did not say)
		string err_body;
		ofstream f;

		auto handler = [&](const httplib::Response& res) -> bool
		{
			status = res.status;
			claimed = res.has_header("Content-Length")
				? (long long)res.get_header_value_u64("Content-Length") : -1;
			// only a 2xx body goes into the part: an error body would break a resume
			if(status / 100 == 2)
				f.open(part, ios::binary | ios::out | (status == 206 ? ios::app : ios::trunc));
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

		auto res = client_for(absolute ? u : url)->Get(absolute ? path_of(u) : u, headers, handler, receiver);
		f.close();
		// the transport gave up: no answer, or a connection that stopped mid-body
		bool transport = res.error() != httplib::Error::Success;

		// a Range we outgrew / a corrupted part: drop it and retry once
		if(status == 416 && part_size > 0 && attempt == 0)
		{
			fs::remove(part);
			continue;
		}

		d.status = status;
		if(status / 100 != 2)
		{
			// nothing of this attempt went into the part, so what was there before it is still there
			d.got = part_size;
			d.broke = transport;
			d.error = transport && status == 0
				? httplib::to_string(res.error())
				: "HTTP " + to_string(status) + " " + err_text({ status, err_body });
			return d;
		}

		d.got = file_bytes(part);
		if(d.got == 0)
		{
			d.error = "a " + to_string(status) + " answer with no bytes in it";
			fs::remove(part);
			return d;
		}

		// an HTML page instead of a file (token rejected / SSO redirect?)
		ifstream head(part, ios::binary);
		string first(4096, '\0');
		head.read(&first[0], (streamsize)first.size());
		first.resize((size_t)head.gcount());
		if(jiracpp_utils::is_html(first))
		{
			d.html = true;
			d.got = 0;
			d.error = "an HTML page instead of the file (token rejected / SSO redirect?)";
			fs::remove(part);
			return d;
		}

		// short of its own Content-Length: a wire that quit, not an instance with less to give
		long long base = status == 206 ? part_size : 0;
		if(claimed >= 0 && d.got - base < claimed)
			transport = true;

		if(transport)
		{
			d.broke = true;
			// what arrived is not lost: naming the part says "half done" wherever this is printed
			d.error = (res.error() != httplib::Error::Success
				? httplib::to_string(res.error())
				: "the answer stopped short of the size it announced")
				+ " -- the bytes that came are kept in " + part.filename().string()
				+ ", where the next ask starts from";
			return d;
		}

		// whole but not the size asked for: the URL now serves something else, so the part goes
		if(want > 0 && d.got != want)
		{
			d.error = "the file is not the size the ticket states";
			fs::remove(part);
			return d;
		}

		if(!move_file(part, out))
			throw runtime_error("cannot move " + part.filename().string() + " into place");
		d.done = true;
		return d;
	}
}

// Every auth we can ask for, in the most likely order; the first that works wins
inline bool Jira::login()
{
	using namespace std;
	using namespace jiracpp_utils;

	// Authentication modes we can try
	vector<pair<Mode, string>> tries;
	if(!email.empty()) tries.push_back({ BASIC_EMAIL, "email" });
	if(!user.empty())  tries.push_back({ BASIC_USER, "user" });
	tries.push_back({ BEARER, "bearer" });
	if(email.empty() && user.empty()) tries.push_back({ BASIC_GUESS, "guess" });

	// Try each, if any succeeds use it
	for(pair<Mode, string>& t : tries)
	{
		mode = t.first;
		clients.clear();	// the clients cache the auth, rebuild them
		for(string ep : { "/rest/api/2/myself", "/rest/api/3/myself" })
		{
			Reply r = get(ep);
			bool good = r.status / 100 == 2;

			if(good)
			{
				mode_name = t.second;	// the word for it, the same one the failure names
				try
				{
					json j = json::parse(r.body);
					me_name = j.value("name", "");
					me_id = j.value("accountId", "");
					me_display = j.contains("displayName") && j["displayName"].is_string()
						? j["displayName"].get<string>() : (me_name.empty() ? "?" : me_name);
				}
				catch(...) {}

				return true;
			}

			// 401/403 = wrong credentials
			if(r.status == 401 || r.status == 403)
				break;
		}
	}

	// Couldn't connect with any of the modes
	mode = NONE;
	mode_name.clear();
	clients.clear();
	string tried;

	// Log the failure
	for(pair<Mode, string>& t : tries)
	{
		if(!tried.empty()) tried += " ";
		tried += t.second;
	}
	log("authentication failed (tried: " + tried + ") -- check the token / --email / --user");

	return false;
}

// the whole ticket: fields, attachments, links, description
inline Issue Jira::fetch(std::string key, std::string fields)
{
	using namespace std;
	Reply r = get("/rest/api/2/issue/" + key + "?fields=" + fields);

	// the key is in the complaint: a run that fetches many has to say which one failed
	if(r.status / 100 != 2)
		throw runtime_error("fetch " + key + ": HTTP " + to_string(r.status) + " " + err_text(r));

	json j;
	try { j = json::parse(r.body); } catch(...) {}
	if(!j.is_object())
		throw runtime_error("fetch " + key + ": unexpected JSON from " + url
			+ " (wrong /rest/api version?)");

	return Issue(*this, j);
}

inline Issue IssueRef::fetch() const { return jira.fetch(key); }

// create: post what the caller wrote; the create screen decides what is required
inline Issue Jira::create(const json& fields)
{
	using namespace std;
	using namespace jiracpp_utils;

	if(!fields.is_object())
		throw runtime_error("create: the fields have to be an object, not " + fields.dump());

	Reply r = post("/rest/api/2/issue", json{{ "fields", fields }}.dump());
	string hint;
	if(r.status == 400)
		try { hint = create_hint(*this, fields); } catch(...) {}   // the hint must not eat the real error
	if(r.status / 100 != 2)
		throw runtime_error("create: HTTP " + to_string(r.status) + " " + err_text(r) + hint);

	json answer;
	try { answer = json::parse(r.body); } catch(...) {}
	string key = answer.value("key", "");
	if(key.empty())
		throw runtime_error("create: accepted, but the answer named no key: "
			+ r.body.substr(0, 200));

	// the ticket as we described it
	// - the answer says id/key/self and nothing else: reading back what we just wrote
	//   is the caller's fetch() to ask for
	json j = { { "id", answer.value("id", "") }, { "key", key }, { "self", answer.value("self", "") },
		{ "fields", fields } };
	return Issue(*this, j);
}

// create_meta: the instance's business, answered by the paged pair
// - the types first, because the caller may have named one
inline std::vector<FieldSpec> Jira::create_meta(std::string_view project, std::string_view type)
{
	using namespace std;
	using namespace jiracpp_utils;

	string base = "/rest/api/2/issue/createmeta/" + url_encode(string(project)) + "/issuetypes";
	auto page = [&](std::string path) -> json
	{
		Reply r = get(path);
		if(r.status / 100 != 2)
			throw runtime_error("createmeta: " + string(project) + " '" + string(type) + "': HTTP "
				+ to_string(r.status) + " " + err_text(r));
		json j;
		try { j = json::parse(r.body); } catch(...) {}
		return j;
	};

	string type_id, offered;
	for(int at = 0; at < CREATE_MAX_PAGES * CREATE_PAGE; at += CREATE_PAGE)
	{
		json j = page(base + "?startAt=" + to_string(at) + "&maxResults=" + to_string(CREATE_PAGE));
		json list = listed(j, "issueTypes");
		for(const json& v : list)
		{
			if(!v.is_object())
				continue;
			string id = text_of(v, "id"), name = text_of(v, "name");
			if(!name.empty())
				offered += (offered.empty() ? "" : ", ") + name;
			if(id == string(type) || same_word(name, type))
				type_id = id;
		}
		long total = listed_total(j);
		if(!type_id.empty() || list.empty() || (total >= 0 && at + CREATE_PAGE >= total))
			break;
	}
	if(type_id.empty())
		throw runtime_error("createmeta: " + string(project) + " has no issue type '" + string(type)
			+ "'" + (offered.empty() ? " -- it offered no types at all" : "; it has: " + offered));

	vector<FieldSpec> out;
	for(int at = 0; at < CREATE_MAX_PAGES * CREATE_PAGE; at += CREATE_PAGE)
	{
		json j = page(base + "/" + url_encode(type_id) + "?startAt=" + to_string(at)
			+ "&maxResults=" + to_string(CREATE_PAGE));
		json list = listed(j, "fields");
		for(const json& v : list)
		{
			if(!v.is_object())
				continue;
			FieldSpec f;
			f.key = text_of(v, "key");
			f.name = text_of(v, "name");
			f.type = text_of(v.value("schema", json::object()), "type");
			f.required = v.value("required", false);
			if(v.value("hasDefaultValue", false))
				f.default_value = v.value("defaultValue", json());
			// an option list comes as allowedValues, a project or a type answers `values`
			f.allowed = v.contains("allowedValues") ? v["allowedValues"] : v.value("values", json());
			f.raw = v;
			if(!f.key.empty())
				out.push_back(f);
		}
		long total = listed_total(j);
		if(list.empty() || (total >= 0 && (long)out.size() >= total))
			break;
	}
	return out;
}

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
			throw runtime_error("search: " + (r.body.empty()
				? "nothing back from " + url + ": a redirect away to a login page, or no "
					"/rest/api/3/search/jql here"
				: jiracpp_utils::is_html(r.body)
					? "an HTML page from " + url + ", not JSON: a login wall, or no /rest/api/3 here"
					: "unexpected JSON from " + url + " (not a search answer?)"));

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

		// isLast says we are done, and no token means done whatever it says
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
