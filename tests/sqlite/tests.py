from harness import Skip, test


def sqlite(name, program):
    @test(name, suite='native', needs=['ffi'])
    def run(t):
        result = t.otium('-L', 'lib', program)
        if 'could not load library' in result.stderr and 'sqlite3' in result.stderr:
            raise Skip('system SQLite library not found')
        t.expect(result, contains=['checks passed'])


sqlite('sqlite raw', 'tests/sqlite/checks.ot')
sqlite('sqlite high-level', 'tests/sqlite/high-level.ot')
