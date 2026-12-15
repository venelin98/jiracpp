# TODO

What `jiracpp.hpp` does not do yet.  The wrapper covers the short path: log in,
read a ticket, read the discussion of a ticket, download its attachments, write a
comment, assign it, set a field, move it to another status, run a JQL search.
Everything below is what a program that keeps growing on top of it runs into next.

Ordered roughly by how soon a caller hits the gap, not by how hard it is.

## HTTP verbs

- `del()` -- there is no DELETE at all.  So nothing can be undone: an issue link
  cannot be removed, a watcher un-watched, a vote retracted, a comment taken back,
  an attachment deleted.  `get` / `post` / `put` can be called directly today, but
  they return a `Reply` and leave the throwing and the error text to the caller.
- `patch()` -- the newer endpoints (some of `/rest/api/3`, most of `/rest/agile`)
  want it.
- `expand=` -- nothing sends it.  No `renderedFields`, no `presentation`, no
  `renderedBody` on comments, no `versionedRepresentations`.
- Conditional requests: no `ETag` / `If-None-Match`, so a re-fetch of a ticket you
  already hold costs the full body again.

## Rate limits and long runs

- `429` and `Retry-After` are not handled: a search over a big project can be
  answered "slow down" and the wrapper treats that as a failure.  The same for a
  `503` with a `Retry-After`.
- The timeouts are constants (`30 s` connect, `3600 s` read/write) -- a caller
  cannot set them, and the download of a 2 GB attachment wants different numbers
  from a `myself` request.
- No resumable download: an attachment that dies at 90% starts again from 0.
- No concurrency: `fetch()` is one request per ticket, and a search of 200 hits
  fetches serially.

## Endpoints

Comments

- `/issue/<key>/comment` (paged: `startAt`, `maxResults`) -- the inline block in a
  ticket answer carries only the first page, and `Issue::comments_total` says when
  there is more.  This is the gap that makes `comments_truncated()` something a
  caller has to look at.
- get / update / delete a single comment; the visibility of one (`group`,
  `role`, `internal`).

Attachments

- upload: `POST /issue/<key>/attachment` with `X-Atlassian-Token: no-check`.
  Reading an issue's files works, putting one back does not.
- metadata of one attachment by id, its thumbnail, and delete.

Links, subtasks, epics

- create and delete an issue link (`POST /rest/api/2/issueLink`,
  `DELETE /issueLink/<id>`) -- `Issue::links` can be read but never written, and
  the link's own id is dropped on the way in.
- remote links (`/issue/<key>/remotelink`): the way a build or a review points at
  a ticket without being a Jira issue.
- subtasks: creating one, and reading `parent` -- a subtask's parent is not a
  `Link`, and today it is not read at all.
- the epic of a story: `Epic Link` is a custom field whose id differs per instance
  (`customfield_10020` on a Server, a named field on a current Cloud), so it needs
  the metadata lookup below before it can be wrapped honestly.

A ticket that is not there yet

- `POST /rest/api/2/issue`: nothing here can make a ticket.  Every verb starts from
  one that already exists, and making one needs `createmeta` for the required
  fields -- so the two belong together.
- `DELETE /rest/api/2/issue/<key>`: the same at the other end (needs `del()`).
- a ticket in the wrong project, or a Bug that should have been a Task: `PUT
  /issue/<key>/move` on a Server, a write of `issuetype` and `project` on a Cloud,
  which drags the fields the new type does not have behind it.
- archive and restore (`POST /issue/<key>/archive`, Cloud): tidying a project
  without deleting the history in it.

Workflow

- `/issue/createmeta` and `/issue/<key>/editmeta`: which fields a project's issue
  type has, which are required to create one, and -- the part that keeps
  `set_field` and `set_status` honest -- the internal id of a field a user calls
  by name, and the fields a given transition demands.  Which fields a move wants
  is learned today by being refused.  Two ends of that are cheap: a Server answers
  `GET .../transitions?expand=fields` with the fields a move demands, and the POST
  takes the incremental `update` arrays next to `fields`, which `set_status` does
  not send.

People

- `/user`, `/user/search` (Cloud: `/users/search` with `startIndex`, `maxResults`,
  `query`): `login()` learns our own account id, and that is the only one
  available.  Assigning by display name, or asking "who else is on this", needs
  a lookup.
- `/user/groups`, `/group`, application roles.
- `reporter`: neither read nor written -- and on a Server it is not an editable
  field at all, it wants `PUT /issue/<key>/attributes/reporter`.

The instance, and state of our own

- `GET /rest/api/2/serverInfo` (deployment type, version): the honest way to tell a
  Cloud from a Server and pick `/rest/api/2` from `/rest/api/3`, instead of
  `login()` trying both and hoping.
- `/issue/<key>/properties`: a name to json blob of our own, kept on the ticket --
  where a script remembers what it did to it last.

Watchers, votes, notification

- `/issue/<key>/watchers`, `/issue/<key>/votes`, `/issue/<key>/notify`.

History

- `/issue/<key>/changelog` (Cloud, paged): who changed what when.  `raw` holds the
  current values only.
- worklogs: list, add, update, delete -- including any time accounting.

Projects and versions

- `/project`, `/project/<key>`, its components and versions; the status
  categories; `GET /issue/<key>/editmeta` as above.
- version endpoints: `relatedIssueCounts`, `merges-to`, release.

Search, second half

- `/rest/api/2/search` is paged with `startAt`, which a current Cloud caps at
  1000 hits: past that the answer wants `/rest/api/3/search/approximate` or JQL
  paging with a `nextPageToken`.
- saved filters (`/filter`, `/filter/<id>`), and `jql` search by filter id.
- `/rest/api/2/labels?query=`: the names an instance knows, which is what a label
  picker autocompletes from; the verbs here see one ticket's list only.

Agile, service desk, assets

- `/rest/agile/1.0`: boards, sprints, backlog, moving an issue between sprints.
- Jira Service Management: customers, requests, SLAs.
- Assets / CMDB: `set_field` accepts the `{"id":"<workspace>:<object>"}` shape, but
  there is no way to list a workspace or resolve an object to a name.

## Fields read out of an answer today

`Issue` takes `summary, status, issuetype, project, assignee, created, updated,
description, attachment, issuelinks, comment, labels` -- `labels` being the one of
those with verbs of its own (`has_label`, `set_labels`, `add_label`,
`remove_label`).  Not read, though the answer carries most of them:

- `reporter`, `creator`, `priority`, `resolution`, `resolutiondate`,
  `components`, `versions`, `fixVersions`, `duedate`, `environment`, `security`.
- `watchers`, `votes`, `timeoriginalestimate`, `timeestimate`, `timespent`,
  `aggregatetime*`, `worklog`, `progress`, `subtasks`, `parent`, `issuelinks[].id`,
  `comment[].updateAuthor`, `comment[].visibility`.
- `project`: only the key.  No name, id or avatar.
- `status`: the name, and the group it belongs to (`status_category`: the Server's
  `new` / `indeterminate`, the Cloud's `to_do` / `in_progress`, `done` in both) --
  which is what "is this finished" asks.  Not read: the
  status' own id, the category's name and colour, and the id of a transition's
  destination (`Transition::to_category` has its group, `to` has its name).
- `description` on a current Cloud is a doc node, not a string: it is left empty
  here rather than flattened.  Turning ADF into text (and back) is its own job.

## Objects not modelled

`User` (a struct with `accountId / name / displayName / emailAddress / avatar` --
the assignee and comment author fields are four loose strings today), `Project`,
`Status`, `IssueType`, `Priority`, `Component`, `Version`,
`Worklog`, `Watcher`, `Vote`, `RemoteLink`, `Property`, `ChangelogEntry`, `Sprint`,
`Board`.

## Rough edges in what is there

- `comment()` sends its argument as the comment `body`, and a body is **wiki
  markup**: Textile 1.2 with Atlassian extensions (the `h3.` / `*bold*` /
  `{{code}}` dialect; Confluence uses the same family).  It has no official file
  extension -- tooling writes `.jwiki` for it, Confluence tooling sometimes
  `.wiki`, and plain `.txt` is as good as anything, since the API only ever sees a
  string.  Nothing here translates anything into it: text arrives as written and
  goes out as written, which is why markdown in a comment (`### heading`,
  `**bold**`) reaches the instance as markup it does not read -- a line starting
  with `#` is a numbered list item.  Translation was tried in the tool and taken
  out again; the cheaper fix is on the writing side, in whatever wrote the text.
- `comment()` returns `""` when the answer named no id, which is also what a
  server that returned something unexpected looks like.
- `comment()` does not touch `Issue::comments`: the list is what the fetch read,
  so a comment just posted is not in it.  Filling in the author and the timestamp
  ourselves would be inventing them.
- `set_field` writes `fields`, which replaces: the endpoint's `update` arrays
  (`add` / `remove` for a multi-select, a component, a fix version) are never sent,
  so a list field is a read-modify-write the caller has to do itself -- the label
  verbs do that internally, and pay a read for it.
- The read-back that verifies a `set_field` holds what was written to a *pattern*,
  not to a shape: every key the written value names has to be in the answer with
  that value, and the enrichment the instance adds around it (the `id` and `self` of
  an option value, the `displayName` of a user) is nobody's business.  The same rule
  one level down, so a list is judged by whether every entry named is somewhere in
  the list that came back: a value dropped or rewritten fails the write, an entry the
  instance added of its own does not.  What it cannot tell is a field that
  *normalises* what it stores -- a pick-list value answered in another case, a date
  in another format -- which reads as a failed write until the caller writes what
  the instance answers.
- `set_status` matches a status or a move by name and posts its id.  It cannot say
  in advance what a move demands: an ending screen that wants a resolution answers
  400 until the caller names one -- the `editmeta` / `expand=fields` lookup above
  is what would let it be asked for before being refused.
- `set_status` asks for the destination by its name: what a move is *called* is not
  accepted ("Start Progress" is a button, not a place a ticket sits), and an
  instance that does not say where its moves land can then only be asked by id.
  Several moves reach one status (`Done` by Close, by Resolve) and the first the
  instance offers wins; an id from `transitions()` is the only way to pick the other.
- `search()` asks for a fixed field list (`SEARCH_FIELDS`); a caller that wants
  more must pass its own string, and there is no way to ask for "all".
- `sanitize_name()` replaces `/` and keeps spaces, which is a policy, not a rule:
  a Windows target wants more characters gone.
- The `clients` map grows per base url and is never trimmed; a run over many
  instances holds them all.
- `err_text()` flattens a Jira error body to one line, which is right for a log
  and lossy for a caller that wants the per-field `errors` map.

## Deliberately not here

- `resolve()` / `reopen()`: "the move that ends it" / "the move back to work" have no
  portable spelling -- a workflow may offer several moves into its ending, and which
  one a caller wants is the caller's to say.  `set_status()` names the status and
  posts it; pycontribs/jira draws the same line (transitions /
  find_transitionid_by_name / transition_issue, nothing more).
- `/rest/api/3` ADF document handling in both directions (see `description`).
- Sessions, cookies, OAuth 2.0 refresh, mTLS: the four auth schemes `login()`
  tries cover token/basic/bearer with a static secret.
- Anything async: the wrapper is a blocking header, and that is the deal.
