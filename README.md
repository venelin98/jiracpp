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


## Examples

### Connect

```cpp
Jira jira("https://company.atlassian.net");
jira.token = getenv("JIRA_API_TOKEN");
jira.email = getenv("JIRA_EMAIL");          // Cloud: e-mail + API token

if(!jira.probe())
    return 1;

cout << format("Logged in as: {}\n", jira.me_display);
```

`probe()` tries email basic, user basic, bearer, then `api-token` basic; the first
2xx wins, and is kept in `mode`.

### Fetch an issue

```cpp
Issue issue = jira.fetch("DEMO-4271");

cout << format("{}  {}  {}  {}\n", issue.key, issue.title, issue.status,
    issue.assignee_display.empty() ? "nobody" : issue.assignee_display);
```

| | |
|---|---|
| `Issue` | `key title type status project created updated assignee_id assignee_name assignee_display description` |
| `issue.attachments` | `Attachment`: `id name content size` |
| `issue.links` | `Link`: `type inward outward key summary` |
| `issue.comments` | `Comment`: `id author_id author_name author_display created updated body` |
| `issue.comments_total`, `issue.comments_truncated()` | how many the ticket says it has (−1 = it did not say), and whether what we hold is all of it |
| `issue.raw` | the JSON as it came: the fields above are read out of it, and anything the wrapper does not model is still in there |

### Read the comments

```cpp
for(auto& c : issue.comments)
    cout << format("{}  {}: {}\n", c.created, c.author_display, c.body);

if(issue.comments_total >= 0 && issue.comments_truncated())
    cout << format("... and {} more\n", issue.comments_total - (long)issue.comments.size());
```

### Write a comment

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

### Search for issues

```cpp
auto found = jira.search(format("project = DEMO AND assignee = {} ORDER BY updated DESC",
    jql_quote(jira.me_display)), 200);              // 200 = limit, 0 = as far as paging goes

cout << format("Found issues: {} of {}\n", found.issues.size(), found.total);

// Print results
for(auto& hit : found.issues)
    cout << format("{}  {}  {}\n", hit.key, hit.status, hit.title);
```

### Download attachments

```cpp
for(auto& a : issue.attachments)
{
    auto d = jira.download_attachment(a, (dir / a.name).string());
    if(!d.done)
        cerr << format("{}: {}\n", a.name, d.error.empty() ? "failed" : d.error);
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
jira.download(format("/plugins/servlet/attachments-export?key={}&id={}", issue.key, id),
    (dir / (issue.key + "_attachments.zip")).string());
```

## Errors

`fetch`, `search`, `assign`, `unassign`, `set_field` and `comment` throw
`runtime_error` naming the verb, the key and the status.  `download` never throws
about the server.  `err_text(Reply)` turns a Jira error body into one line when you
use `get` / `post` / `put` directly.

## License

MIT, in `LICENSE`.  The header itself carries the copyright, the SPDX tag and a
pointer to the licence.
