import csv, json, statistics, pathlib
root = pathlib.Path(__file__).resolve().parent.parent
out = root / 'build' / 'perf'
summary = {}
runtime = out / 'runtime.csv'
if runtime.exists():
    rows = list(csv.DictReader(runtime.open(encoding='utf-8-sig')))
    groups = {}
    for row in rows:
        if not (row.get('repeat') or '').isdigit(): continue
        key = tuple(row.get(k, '') for k in ('case','N','key_bytes','hit_mode','dependency','impl'))
        groups.setdefault(key, []).append(row)
    result = []
    for key, items in groups.items():
        times = [float(x['ns_per_query']) for x in items]
        result.append(dict(zip(('case','N','key_bytes','hit_mode','dependency','impl'), key), median_ns=statistics.median(times), min_ns=min(times), max_ns=max(times), repeats=len(times), metadata_bytes=items[0]['metadata_bytes'], sizeof_map=items[0]['sizeof_map'], backend=items[0]['backend'], attempts=items[0]['attempts']))
    if result:
        with (out/'runtime_summary.csv').open('w', newline='', encoding='utf-8') as f:
            writer=csv.DictWriter(f,fieldnames=list(result[0]));writer.writeheader();writer.writerows(result)
    summary['runtime_rows']=len(rows)
    summary['runtime_groups']=len(result)
compile_path = out/'compile.csv'
if compile_path.exists():
    rows=list(csv.DictReader(compile_path.open(encoding='utf-8-sig')))
    summary['compile_runs']=len(rows)
    summary['compile_failures']=[r for r in rows if r.get('exit_code')!='0']
    compiled = []
    for r in rows:
        item = dict(r)
        item['cc1plus_peak_mib'] = round(float(r.get('cc1plus_peak_working_set64_bytes') or 0) / 1048576, 2)
        item['tree_peak_mib'] = round(float(r.get('sampled_tree_peak_rss_bytes') or 0) / 1048576, 2)
        log = out / r['ftime_report_log']
        if log.exists():
            for line in log.read_text(encoding='utf-8',errors='replace').splitlines():
                if 'constant expression evaluation' in line: item['constexpr_ftime_report'] = line.strip()
                if 'constexpr' in line and 'exceeds limit' in line: item['limit_diagnostic'] = line.strip()
        compiled.append(item)
    if compiled:
        fields = sorted(set().union(*(x.keys() for x in compiled)))
        with (out/'compile_summary.csv').open('w', newline='', encoding='utf-8') as f:
            writer=csv.DictWriter(f,fieldnames=fields);writer.writeheader();writer.writerows(compiled)
(out/'summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2),encoding='utf-8')
print(json.dumps({k:v for k,v in summary.items() if k!='compile_failures'},ensure_ascii=False))