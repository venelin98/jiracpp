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

if(!jira.login())                       // email basic, user basic, bearer, api-token:
    return 1;                           // the first one that works is kept in `mode`

cout << format("Logged in as: {}\n", jira.me_display);
```

### Fetch an issue

```cpp
Issue issue = jira.fetch("DEMO-4271");

cout << format("{}  {}  {}  {}\n", issue.key, issue.summary, issue.status,
    issue.assignee_display.empty() ? "nobody" : issue.assignee_display);
```

| | |
|---|---|
| `key`, `summary`, `type`, `project` | what it is |
| `status`, `created`, `updated` | where it stands and when |
| `assignee_id`, `assignee_name`, `assignee_display` | who owns it |
| `labels` | its tags, in the instance's spelling |
| `description` | the body |
| `attachments` | `id`, `name`, `content` (the url), `size` |
| `comments`, `comments_total` | the discussion, oldest first, and how many there really are |
| `links` | `type`, `inward`/`outward`, and the `key`/`summary` of the other issue |
| `raw` | the whole JSON as it came, for anything not modelled |


### Read the comments

```cpp
for(auto& c : issue.comments)
    //                             Time,      Creator,          Content
    cout << format("{}  {}: {}\n", c.created, c.author_display, c.body);
```

### Write a comment

```cpp
std::string id = issue.comment("logs are in the attachment, closing this out");
issue.delete_comment(id);      // the instance answers with nothing; our copy of the discussion drops it
```

### Assign the issue

```
issue.assign(jira.me_id);           // to yourself
issue.assign("5f1b2c3d4e5f6a7b8c"); // to anyone, by account id
issue.unassign();                   // nobody
```

### Read and edit the labels

```cpp
for(auto& l : issue.labels)
    cout << l << ' ';

if(issue.has_label("Needs-Trace"))         // Jira matches labels ignoring case
    issue.remove_label("needs-trace");     // -> the list without it

issue.add_label("waiting-on-reporter");    // no request at all when it is there
issue.set_labels({ "audio", "verified" }); // the whole list, replaced
```

### Move a ticket in the workflow

```cpp
for(auto& t : issue.transitions())      // what this instance offers right now
    cout << format("{}  {} -> {} [{}]\n", t.id, t.name, t.to, t.to_category);

issue.set_status("Done");               // the move that lands on Done
issue.set_status("Resolved", json{{ "resolution", json{{ "name", "Done" }} }});
issue.set_status("31");                 // or a move id from the list above
```

A status is not a field: it moves by a transition, and which ones exist is the
instance's business.

### Search for issues

```cpp
auto found = jira.search(format("project = DEMO AND assignee = {} ORDER BY updated DESC",
    jql_quote(jira.me_display)), 200);              // 200 = limit, 0 = as far as paging goes

cout << format("Found issues: {} of {}\n", found.issues.size(), found.total);

// Print results
for(auto& hit : found.issues)
    cout << format("{}  {}  {}\n", hit.key, hit.status, hit.summary);
```

### Download attachments

```cpp
for(auto& a : issue.attachments)
    // Downloads to dir/ATTACHMENT_NAME
    jira.download_attachment(a, dir / a.name);
```

### Set custom fields

```
// A field is named by its internal id (`customfield_NNNNN`), never by its name
issue.set_field("customfield_10010", "Widget");   // a pick list, a date, an Assets reference...
issue.set_field("customfield_20401", json::array({ json{{ "id", "ws-1:4242" }} }));
issue.set_field("customfield_10010", nullptr);    // cleared
```


### Create an issue

```cpp
Issue made = jira.create(json{
    {"project", {{"key", "DEMO"}}}, {"issuetype", {{"name", "Bug"}}},
    {"summary", "Audio cuts out on resume"}, {"description", "happens after a pause"},
    {"labels", {"audio", "bench"}}, {"customfield_10037", {{"value", "Sev 2"}}}});

cout << format("{}\n", made.key);       // the answer names id/key/self and nothing else
```


### What a create demands

```cpp
for(const FieldSpec& f : jira.create_meta("DEMO", "Bug"))   // type by name or by id
    if(f.required)
        cout << format("{} ({}) takes {}\n    {}\n", f.name, f.key, f.type, f.allowed.dump());
```

| | |
|---|---|
| `key`, `name`, `type` | what the write calls it, what a person calls it, the class of the value |
| `required` | the screen will not do without it |
| `default_value` | what it offers when left alone, `null` when it offers nothing |
| `allowed` | the values it takes — options, versions, users, projects |
| `raw` | the entry as it came: `schema.system`, `autoCompleteUrl`, the `operations` allowed |
| behind it | two paged reads: `.../createmeta/<project>/issuetypes`, then `.../issuetypes/<type id>` |
| a type that is not there | throws with the list of the ones that are |

### Clone an issue

```cpp
Issue copy = issue.clone("Audio cuts out on resume - EU build");  // its own summary, a Cloners link back
Issue elsewhere = issue.clone("the same, in another project",     // CHANGED over the top,
    json{{"project", {{"key", "OTHER"}}}, {"parent", nullptr}}, false); // and no link
```

| | |
|---|---|
| how | the Clone button is a private endpoint: the source is read with `*all` and the half a clone may have is reposted |
| `summary` | the first argument — the source's own would be a duplicate, an empty one throws |
| `CHANGED` | written over the copied fields: another project, a dropped `parent`, a fix version |
| third argument | `true` puts the **Cloners** link between the two the way the UI does; `false` leaves no trail back |
| carried | `description`, `environment`, `labels`, `components`, `versions`, `fixVersions`, `duedate`, `priority`, `parent`, `security`, and **every `customfield_*` that has a value** |
| as it was | each value reposted the way the instance gave it — an option, a version, a user, a doc-node description |
| not carried | `status`, `resolution`, the times, votes, watches, worklog, comments, attachments, links |
| `assignee` | a clone starts unassigned |
| `reporter` | dropped: it is the writer, and instances refuse another one's |
| `project`, `issuetype` | the source's, unless `CHANGED` writes them over |
| `parent` | carried: a clone into another project needs a parent of that project, or it is dropped |

### Link two issues, upload a file, delete an issue

```cpp
issue.link("DEMO-1198011", "Blocks");  // the type name as the instance spells it; this side inward

for(const Attachment& a : issue.upload("/tmp/trace.log"))  // whole file in memory, X-Atlassian-Token: no-check
    cout << format("{} is now at {}\n", a.name, a.content); // what the instance says it kept

issue.remove();     // plain: no deleteSubtasks, so an instance refuses one that has them
```


## Errors

`fetch`, `search`, `create`, `create_meta`, `clone`, `link`, `upload`, `remove`,
`assign`, `unassign`, `set_field`, `set_status`, `comment`, `delete_comment` and the
label verbs throw `runtime_error` naming what they were doing: `fetch DEMO-42: HTTP 404
Issue does not exist or you do not have permission to view it.`  Downloads answer
instead of throwing; `err_text(Reply)` turns a Jira error body into one line when you
use `get` / `post` / `put` directly.

## License

MIT -- the text is in `LICENSE`, the one place it is written out.  `jiracpp.hpp` carries
the copyright and `SPDX-License-Identifier: MIT` in place of the text.
