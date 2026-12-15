"""Apply the activity observer to an isolated copy of Lume Account Web.

The input and output must both be on a local staging host. This script does
not connect to production, build an image, or deploy anything.
"""

from hashlib import sha256
from pathlib import Path
import argparse


EXPECTED = {
    "server.js": "d05b6521908240b8dee5a15c08cbf713d96fa7ec43b9d34dbad3925a169fd89d",
    "device-session-api.js": "13a8f0dbc728e630363066480ad6bb83d3887566e1b67ec2c03a79237932f0e3",
    "device-session-store.js": "bda42abc5ec0345e74e47646a06d3b9b47803eae6889c8eae4f4dd83f8f9b061",
}


def substitute(data, old, new):
    old, new = old.encode("utf-8"), new.encode("utf-8")
    if data.count(old) != 1:
        raise SystemExit("Ambiguous account service integration point")
    return data.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("staged_service", type=Path)
    args = parser.parse_args()
    source = args.staged_service.resolve(strict=True) / "src"
    originals = {}
    for name, digest in EXPECTED.items():
        data = (source / name).read_bytes()
        if sha256(data).hexdigest() != digest:
            raise SystemExit(f"Unexpected baseline: {name}")
        originals[name] = data
    observer = source / "account-activity.js"
    if observer.exists():
        raise SystemExit("Presence collector already exists in staging tree")

    api = substitute(
        originals["device-session-api.js"],
        "function createDeviceSessionApi({ store, authenticate }) {",
        "function createDeviceSessionApi({ store, authenticate, activity }) {",
    )
    api = substitute(
        api,
        "    if (request.method === 'POST') {\n"
        "      const result = store.register(identity.subject, id);\n"
        "      writeJson(response, 200, { ok: true, active: result.active });\n"
        "      return;\n"
        "    }\n"
        "    writeJson(response, 200, { ok: true, active: store.isActive(identity.subject, id) });",
        "    const active = request.method === 'POST' ? store.register(identity.subject, id).active :\n"
        "      store.isActive(identity.subject, id);\n"
        "    if (active === true && activity) {\n"
        "      response.once('finish', () => {\n"
        "        try { activity.observe(identity.subject); } catch {}\n"
        "      });\n"
        "    }\n"
        "    writeJson(response, 200, { ok: true, active });",
    )
    server = substitute(
        originals["server.js"],
        "const { createDeviceSessionApi } = require('./device-session-api');",
        "const { createDeviceSessionApi } = require('./device-session-api');\n"
        "const { createAccountActivity } = require('./account-activity');",
    )
    server = substitute(
        server,
        "  const deviceSessionApi = createDeviceSessionApi({\n    store:",
        "  const deviceSessionApi = createDeviceSessionApi({\n"
        "    activity: {\n"
        "      observe(subject) { activity?.observe(subject); },\n"
        "    },\n"
        "    store:",
    )
    # Start only after the server's required dependency initialization succeeds.
    server = substitute(
        server,
        "  const deviceSessionApi = createDeviceSessionApi(",
        "  let activity;\n  const deviceSessionApi = createDeviceSessionApi(",
    )
    server = substitute(
        server,
        "    deviceSessionApi,\n  });",
        "    deviceSessionApi,\n  });\n"
        "  try {\n"
        "    activity = createAccountActivity({\n"
        "      directory: '/data',\n"
        "      onProblem: () => console.warn('account_activity_snapshot_unavailable'),\n"
        "    });\n"
        "    server.once('close', () => { void activity.close(); });\n"
        "  } catch { console.warn('account_activity_snapshot_unavailable'); }",
    )
    observer.write_bytes(Path(__file__).with_name(observer.name).read_bytes())
    (source / "device-session-api.js").write_bytes(api)
    (source / "server.js").write_bytes(server)
    print("Prepared account activity collector in the local staging tree")


if __name__ == "__main__":
    main()
