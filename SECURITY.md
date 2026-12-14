# Security policy

Only the latest release gets security fixes.

Do not open a public issue for a security problem. Report it on the
repository's **Security** tab (**Report a vulnerability**) with the affected
part and commit, a reproducing file or steps, what happens, your platform and
OpenUSD version. Expect an answer within two weeks.

Scene files are untrusted input, and any OpenUSD application can load the
plugin. A file that crashes, hangs, uses unbounded memory or reads out of
bounds is a bug. A scene can name any file your account can read; open unknown
scenes with an account without access to sensitive files. The plugin runs no
code from scenes. Report problems in OpenUSD or MaterialX to their projects.
