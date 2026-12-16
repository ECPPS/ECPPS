---
title: Release notes
---

# Release notes

Notes from recent nightly builds. [View all releases on GitHub](https://github.com/ECPPS/ECPPS/releases).

{% assign generated_releases = site.nightly_releases | sort: "release_date" | reverse %}
{% assign archived_releases = site.pages | where_exp: "page", "page.release_date" | sort: "release_date" | reverse %}
{% for release in generated_releases %}
{{ release.content }}
{% endfor %}
{% for release in archived_releases %}
{% assign generated_date = generated_releases | where: "release_date", release.release_date | first %}
{% unless generated_date %}
{{ release.content }}
{% endunless %}
{% endfor %}
