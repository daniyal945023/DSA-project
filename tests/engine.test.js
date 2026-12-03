const assert = require('node:assert/strict');
const path = require('node:path');
const Module = require(path.join(__dirname, '..', 'public', 'engine.js'));

function withUtf8Pointers(values, callback) {
    const pointers = values.map(value => Module.allocateUTF8(value));
    try {
        return callback(...pointers);
    } finally {
        pointers.forEach(pointer => Module._free(pointer));
    }
}

function processFiles(bankCsv, glCsv) {
    Module.FS.writeFile('/bank_test.csv', bankCsv);
    Module.FS.writeFile('/gl_test.csv', glCsv);
    return withUtf8Pointers(
        ['/bank_test.csv', '/gl_test.csv'],
        (bankPath, glPath) => Module._processFilesFromMEMFS(bankPath, glPath)
    );
}

function queryAmountRange(minimum, maximum) {
    return withUtf8Pointers(
        [minimum, maximum],
        (minPtr, maxPtr) => Module._queryAmountRange(minPtr, maxPtr)
    );
}

Module.onRuntimeInitialized = () => {
    try {
        const header = 'Transaction_ID,Date,Amount,Description\n';
        const glCsv = header +
            'A1,2026-01-01,10.00,Alpha vendor\n' +
            'DUP,2026-01-02,20.005,"Dup, ""Vendor"""\n';
        const bankCsv = header +
            'A1,2026-01-01,10.00,Alpha vendor\n' +
            'A1,2026-01-01,10.00,Duplicate bank row\n' +
            'DUP,2026-01-02,20.01,"Dup, ""Vendor"""\n' +
            'DUP,2026-01-02,20.01,Second duplicate\n' +
            'B1,2026-01-03,40,Beta vendor\n';

        assert.equal(processFiles(bankCsv, glCsv), 0);
        assert.equal(Module._getTotalProcessed(), 5);
        assert.equal(Module._getTotalMatched(), 2);
        assert.equal(Module._getTotalUnmatched(), 3);
        assert.equal(Module._getDiscrepancyQueueSize(), 3);
        assert.equal(
            withUtf8Pointers(['Dup,'], prefix => Module._searchVendorPrefix(prefix)),
            1
        );

        assert.equal(queryAmountRange('20.01', '40.00'), 3);
        const rangeReport = Module.FS.readFile('/amount_range_report.csv', { encoding: 'utf8' });
        assert.match(rangeReport, /DUP,2026-01-02,20\.01,"Dup, ""Vendor""",MATCHED/);
        assert.match(rangeReport, /B1,2026-01-03,40\.00,Beta vendor,UNMATCHED/);
        assert.equal(queryAmountRange('41.00', '40.00'), -2);
        assert.equal(queryAmountRange('not-money', '40.00'), -1);

        assert.equal(
            Module.UTF8ToString(Module._popHighestDiscrepancy()),
            'B1 | 40.00 | Beta vendor'
        );
        assert.equal(Module._getDiscrepancyQueueSize(), 2);
        assert.equal(
            Module.UTF8ToString(Module._popHighestDiscrepancy()),
            'DUP | 20.01 | Second duplicate'
        );
        assert.equal(Module._getDiscrepancyQueueSize(), 1);

        const nextRun = header + 'A1,2026-02-01,10.00,New vendor\n';
        assert.equal(processFiles(nextRun, header), 0);
        assert.equal(Module._getTotalProcessed(), 1);
        assert.equal(Module._getTotalMatched(), 0);
        assert.equal(Module._getTotalUnmatched(), 1);
        assert.equal(Module._getDiscrepancyQueueSize(), 1);
        assert.equal(
            withUtf8Pointers(['Alpha'], prefix => Module._searchVendorPrefix(prefix)),
            0
        );
        assert.equal(
            withUtf8Pointers(['New'], prefix => Module._searchVendorPrefix(prefix)),
            1
        );
        assert.equal(queryAmountRange('10.00', '10.00'), 1);
        const auditReport = Module.FS.readFile('/reconciliation_report.csv', { encoding: 'utf8' });
        assert.equal(auditReport.split('\n').filter(Boolean).length, 2);
        assert.match(auditReport, /A1,2026-02-01,10\.00,New vendor,UNMATCHED/);

        const malformedBank = header + 'incomplete,row\n';
        assert.equal(processFiles(malformedBank, header), -3);
        assert.equal(Module._getTotalProcessed(), 0);
        console.log('Engine integration tests passed');
    } catch (error) {
        console.error(error);
        process.exitCode = 1;
    }
};
