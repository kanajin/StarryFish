"""Synthetic MCP stdio -> Unix socket -> shared session; never opens a browser/profile."""
import json
import os
import tempfile
from pathlib import Path
import select
import subprocess
import sys
import time


def line(process):
    if not select.select([process.stdout], [], [], 5)[0]:
        raise RuntimeError('synthetic MCP response timed out')
    result = process.stdout.readline()
    if not result:
        raise RuntimeError('synthetic MCP process closed output')
    return result


def main():
    executable = Path(sys.argv[1]).resolve()
    server = subprocess.Popen([str(executable), '--fixture-server'], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    client = None
    try:
        pid = int(line(server))
        assert pid == server.pid
        client = subprocess.Popen([str(executable), '--capture-mcp', str(pid)], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        serial = 0

        def call(method, params=None):
            nonlocal serial
            serial += 1
            request = {'jsonrpc': '2.0', 'id': serial, 'method': method}
            if params is not None:
                request['params'] = params
            client.stdin.write(json.dumps(request) + '\n')
            client.stdin.flush()
            response = json.loads(line(client))
            assert response['jsonrpc'] == '2.0' and response['id'] == serial
            return response

        def tool(name, arguments=None, error=False):
            response = call('tools/call', {'name': name, 'arguments': arguments or {}})['result']
            assert response['isError'] is error and len(response['content']) == 1
            payload = json.loads(response['content'][0]['text'])
            assert ('error' in payload) is error
            return payload.get('error') if error else payload['result']

        initialized = call('initialize', {'protocolVersion': '2025-06-18'})['result']
        assert initialized['protocolVersion'] == '2025-06-18'
        client.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
        client.stdin.flush()
        tools = call('tools/list')['result']['tools']
        assert {item['name'] for item in tools} == {
            'gbf_capture_start', 'gbf_capture_status', 'gbf_capture_read', 'gbf_capture_stop', 'gbf_capture_clear'}
        for item in tools:
            assert item['inputSchema']['additionalProperties'] is False
            assert item['annotations']['openWorldHint'] is False
        start_schema = next(item['inputSchema'] for item in tools if item['name'] == 'gbf_capture_start')
        assert start_schema['properties']['mode']['enum'] == ['bounded', 'rolling']
        assert start_schema['properties']['retention_seconds']['enum'] == [600] and len(start_schema['oneOf']) == 2
        assert call('ping')['result'] == {}
        started = tool('gbf_capture_start')
        capture = started['capture_id']
        assert started['state'] == 'active' and started['deadline_ms'] - started['started_at_ms'] == 120000
        assert started['mode'] == 'bounded' and started['retention_seconds'] == started['expired_records'] == 0
        assert 'arming' in started['observer_state']
        assert tool('gbf_capture_start', error=True) == 'capture_already_active'
        args = {'capture_id': capture}
        status = tool('gbf_capture_status', args)
        assert status['record_count'] == 1
        page = tool('gbf_capture_read', {**args, 'limit': 1})
        record = page['records'][0]
        assert record['capture_id'] == capture and record['view_id'] == 7
        assert record['body']['json'] == {'damage': 42, 'token': '[REDACTED]'}
        assert page['has_more'] is False and page['next_cursor'] == 1
        assert tool('gbf_capture_read', {**args, 'cursor': 1})['records'] == []
        assert tool('gbf_capture_stop', args)['state'] == 'stopped'
        assert tool('gbf_capture_read', args)['records'] == page['records']
        for invalid, reason in [
            ({'mode': None}, 'mode_must_be_bounded_or_rolling'),
            ({'mode': 'rolling', 'duration_seconds': None}, 'rolling_rejects_duration_seconds'),
            ({'retention_seconds': 600}, 'bounded_rejects_retention_seconds'),
            ({'mode': 'rolling', 'retention_seconds': True}, 'retention_must_be_integer_600'),
            ({'mode': 'rolling', 'retention_seconds': 599}, 'retention_must_be_integer_600'),
            ({'mode': 'rolling', 'extra': 1}, 'unknown_argument'),
        ]:
            assert tool('gbf_capture_start', invalid, error=True) == reason
        assert tool('gbf_capture_read', args)['records'] == page['records']
        assert tool('gbf_capture_stop', {**args, 'mode': 'rolling'}, error=True) == 'unknown_argument'
        assert tool('gbf_capture_read', {**args, 'cursor': True}, error=True) == 'invalid_pagination'
        assert tool('gbf_capture_clear', {'capture_id': None}, error=True) == 'capture_id_must_be_string'
        rolled = tool('gbf_capture_start', {'mode': 'rolling', 'retention_seconds': 600})
        assert rolled['mode'] == 'rolling' and rolled['retention_seconds'] == 600 and rolled['deadline_ms'] == 0
        assert rolled['capture_id'] != capture and tool('gbf_capture_read', args, error=True) == 'unknown_capture_id'
        args = {'capture_id': rolled['capture_id']}
        page = tool('gbf_capture_read', args)
        assert page['state'] == 'active' and page['records'][0]['record_id'] == 1 and not page['cursor_gap']
        if '--wait-for-retention' in sys.argv[2:]:
            since = time.monotonic()
            time.sleep(601)
            page = tool('gbf_capture_read', args)
            assert page['state'] == 'active' and page['capture_id'] == args['capture_id']
            assert page['expired_records'] == 1 and page['dropped_records'] == page['buffer_bytes'] == 0
            assert page['next_cursor'] == 1 and page['cursor_gap'] and not page['has_more'] and not page['records']
            print(f'PASS same rolling session aged out one record after {time.monotonic() - since:.2f}s', flush=True)
        assert tool('gbf_capture_stop', args)['state'] == 'stopped'
        assert tool('gbf_capture_read', args)['records'] == page['records']
        cleared = tool('gbf_capture_clear', args)
        assert cleared['state'] == 'cleared' and cleared['record_count'] == 0 and cleared['capture_id'] == ''
        assert tool('gbf_capture_status', args, error=True) == 'unknown_capture_id'
        assert 'error' in call('unsupported_method')
        client.stdin.close()
        assert client.wait(timeout=5) == 0 and client.stderr.read() == ''
        server.stdin.close()
        assert server.wait(timeout=5) == 0 and server.stderr.read() == ''
        missing = subprocess.run([str(executable), '--capture-mcp', str(pid)],
                                 input='{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"gbf_capture_start"}}\n',
                                 capture_output=True, text=True, timeout=5, check=True)
        response = json.loads(missing.stdout)['result']
        assert response['isError'] is True and not missing.stderr
        assert json.loads(response['content'][0]['text'])['error'] == 'browser_capture_endpoint_unavailable'
        print('PASS MCP stdio/socket handshake, tools, capture lifecycle, redaction and unavailable browser; browser NOT_STARTED')
    finally:
        for process in (client, server):
            if process and process.poll() is None:
                process.terminate()
                process.wait(timeout=5)


if __name__ == '__main__':
    if sys.platform == 'linux':
        with tempfile.TemporaryDirectory(prefix='starryfish-mcp-', dir='/tmp') as runtime:
            os.environ['XDG_RUNTIME_DIR'] = runtime
            main()
    else:
        main()
