# Agent Compromise Response

1. Isolate the machine at the network level immediately.
2. Revoke it in the controller with `POST /control/agents/delete {"agent_id":"..."}`.
3. Verify revocation in controller state and trust records.
4. Stop the remote service over out-of-band access:

```bash
sudo systemctl stop tsh-agent
sudo systemctl disable tsh-agent
```

5. Preserve evidence before reimaging:

```bash
sudo tar -czf /tmp/tsh-evidence.tgz /var/log/tsh /etc/tsh 2>/dev/null
```

6. Review audit logs for all commands executed by the agent in the last 30 days.
7. Check for lateral movement based on those commands.
8. Reimage the host before re-enrolling it.
9. Post-incident, check controller logs for reused pairing codes, repeated registration failures, and the same token from multiple IPs.
