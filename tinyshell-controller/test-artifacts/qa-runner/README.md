# TinyShell QA Runner

Open `index.html` in a browser to use the visual TinyShell acceptance-test runner.

The runner is a standalone artifact for manual and demo QA sessions. It does not
modify the Qt controller build and does not require a web server.

Suggested flow:

1. Start the controller GUI with `../../start.sh --gui`.
2. Open `index.html`.
3. Run the modules that match the live QA session.
4. Export the generated report and store it with the session artifacts.
