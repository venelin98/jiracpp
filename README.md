# jiracpp.hpp — a C++ header-only Jira API access

Connect to jira, fetch and edit issues, perform searches.  One header.

## Dependencies

| | |
|---|---|
| C++17 | |
| OpenSSL | its headers, and `-lssl -lcrypto` |
| cpp-httplib | header-only |
| nlohmann/json | header-only |

    g++ -std=c++17 myprog.cpp -lssl -lcrypto

## Connect

```cpp
Jira jira("https://company.atlassian.net");
jira.token = getenv("JIRA_API_TOKEN");
jira.email = getenv("JIRA_EMAIL");          // Cloud: e-mail + API token

if(!jira.probe())
    return 1;

cout << "Logged in as: " << jira.me_display << "\n";
```

`probe()` tries email basic, user basic, bearer, then `api-token` basic; the first
2xx wins, and is kept in `mode`.

## Fetch an issue

```cpp
Issue issue = jira.fetch("DEMO-4271");

cout << issue.key << "  " << issue.title << "  " << issue.status << "  "
     << (issue.assignee_display.empty() ? "nobody" : issue.assignee_display) << "\n";
```

| | |
|---|---|
| `Issue` | `key title type status project created updated assignee_id assignee_name assignee_display description` |
| `issue.attachments` | `Attachment`: `id name content size` |
| `issue.links` | `Link`: `type inward outward key summary` |
| `issue.raw` | the JSON as it came: comments, and everything else not modelled |

## Write

```cpp
issue.comment("logs are in the attachment, closing this out");   // -> the id of the new comment

issue.assign(jira.me_id);           // to yourself
issue.assign("5f1b2c3d4e5f6a7b8c"); // to anyone, by account id
issue.unassign();                   // nobody

// A field is named by its internal id (`customfield_NNNNN`), never by its name
issue.set_field("customfield_10010", "Widget");   // a pick list, a date, an Assets reference...
issue.set_field("customfield_20401", json::array({ json{{ "id", "ws-1:4242" }} }));
issue.set_field("customfield_10010", nullptr);    // cleared
```

## Search

```cpp
auto found = jira.search("project = DEMO AND assignee = " + jql_quote(jira.me_display)
    + " ORDER BY updated DESC", 200);          // 200 = limit, 0 = as far as paging goes

cout << "Found issues: " << found.issues.size() << " of " << found.total << "\n";

// Print results
for(auto& hit : found.issues)
    cout << hit.key << "  " << hit.status << "  " << hit.title << "\n";
```

## The files of an issue

```cpp
for(auto& a : issue.attachments)
{
    auto d = jira.download_attachment(a, (dir / a.name).string());
    if(!d.done)
        cerr << a.name << ": " << (d.error.empty() ? "failed" : d.error) << "\n";
}
```

| | |
|---|---|
| `done` | the file is in place and complete |
| `got` / `want` | bytes that arrived / the size we asked for (0 = we did not know) |
| `status` | HTTP status of the last attempt, 0 = no answer |
| `error` | what the instance said, `err_text()` already read |
| `no_url` / `html` | nothing was offered to download from / an HTML page came back: SSO redirect, token rejected |

```cpp
json idj = issue.raw["id"];
string id = idj.is_string() ? idj.get<string>() : idj.dump();
jira.download("/plugins/servlet/attachments-export?key=" + issue.key + "&id=" + id,
    (dir / (issue.key + "_attachments.zip")).string());
```

## Errors

`fetch`, `search`, `assign`, `unassign`, `set_field` and `comment` throw
`runtime_error` naming the verb, the key and the status.  `download` never throws
about the server.  `err_text(Reply)` turns a Jira error body into one line when you
use `get` / `post` / `put` directly.

## Tests

```
./test/run_tests.sh          # 6 files, 242 checks: a fake Jira on localhost
```

## License

MIT, in `LICENSE`.  The header itself carries the copyright, the SPDX tag and a
pointer to the licence.
