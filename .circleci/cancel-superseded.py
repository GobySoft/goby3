#!/usr/bin/env python3
"""Cancels the commit workflows of older pipelines on this pipeline's branch (3.0 in practice).

CircleCI never auto-cancels on the default branch, so each merge would otherwise build and
upload packages that the next merge's packages replace a few minutes later. A workflow whose
continuous-upload has started is left to finish: a half-sent upload would leave files in the
repository's incoming directory.
"""

import json
import os
import sys
import urllib.parse
import urllib.request

API = "https://circleci.com/api/v2"
PROJECT = "gh/GobySoft/goby3"
ACTIVE = {"running", "on_hold", "failing"}


def call(method, path):
    request = urllib.request.Request(
        API + path,
        method=method,
        headers={"Circle-Token": os.environ["CIRCLECI_API_TOKEN"], "Accept": "application/json"},
    )
    with urllib.request.urlopen(request, timeout=30) as response:
        return json.load(response)


def upload_started(workflow_id):
    jobs = call("GET", f"/workflow/{workflow_id}/job")["items"]
    return any(j["name"] == "continuous-upload" and j.get("started_at") for j in jobs)


def main():
    this_pipeline = int(os.environ["PIPELINE_NUMBER"])
    branch = urllib.parse.quote(os.environ["CIRCLE_BRANCH"], safe="")
    pipelines = call("GET", f"/project/{PROJECT}/pipeline?branch={branch}")["items"]

    for pipeline in pipelines:
        if pipeline["number"] >= this_pipeline:
            continue
        for workflow in call("GET", f"/pipeline/{pipeline['id']}/workflow")["items"]:
            if workflow["name"] != "commit" or workflow["status"] not in ACTIVE:
                continue
            if upload_started(workflow["id"]):
                print(f"pipeline {pipeline['number']}: uploading, left to finish")
                continue
            call("POST", f"/workflow/{workflow['id']}/cancel")
            print(f"pipeline {pipeline['number']}: cancelled, superseded by {this_pipeline}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
