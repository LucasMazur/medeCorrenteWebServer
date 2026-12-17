import os, sqlite3, time, math, statistics
from pathlib import Path
from datetime import datetime
from threading import RLock
from contextlib import contextmanager
from flask import Flask, jsonify, render_template, request

ROOT=Path(__file__).resolve().parent
DB=Path(os.environ.get("MEDIDOR_DB", ROOT.parent/"data"/"ensaios.sqlite3"))
CHANNELS=("1A","2A","1B","2B","3B")
TARGET=20000
LOCK=RLock()
app=Flask(__name__)
app.json.ensure_ascii=False

def connect():
    DB.parent.mkdir(parents=True,exist_ok=True)
    c=sqlite3.connect(DB,timeout=10)
    c.row_factory=sqlite3.Row
    c.execute("PRAGMA foreign_keys=ON")
    return c

@contextmanager
def db_session():
    c=connect()
    try:
        yield c
        c.commit()
    except Exception:
        c.rollback()
        raise
    finally:
        c.close()

def init():
    with db_session() as c:
        c.executescript("""
        CREATE TABLE IF NOT EXISTS tests(
            id INTEGER PRIMARY KEY,name TEXT NOT NULL,switch_type TEXT NOT NULL,
            product_line TEXT NOT NULL,started_at REAL NOT NULL,ended_at REAL,
            status TEXT NOT NULL DEFAULT 'running',paused_at REAL,
            paused_seconds REAL NOT NULL DEFAULT 0,
            operator TEXT NOT NULL DEFAULT '', classification TEXT NOT NULL DEFAULT 'Teste',
            reference_type TEXT NOT NULL DEFAULT '', reference_code TEXT NOT NULL DEFAULT '',
            rvp_code TEXT NOT NULL DEFAULT '', notes TEXT NOT NULL DEFAULT '',
            phase TEXT NOT NULL DEFAULT 'durability', initial_approved INTEGER NOT NULL DEFAULT 0
        );
        CREATE TABLE IF NOT EXISTS channel_state(
            test_id INTEGER NOT NULL REFERENCES tests(id),channel TEXT NOT NULL,
            cycles INTEGER NOT NULL DEFAULT 0,current_a REAL NOT NULL DEFAULT 0,
            last_event_at REAL, active INTEGER NOT NULL DEFAULT 1,PRIMARY KEY(test_id,channel)
        );
        CREATE TABLE IF NOT EXISTS events(
            id INTEGER PRIMARY KEY,test_id INTEGER NOT NULL REFERENCES tests(id),
            channel TEXT NOT NULL,cycle_number INTEGER NOT NULL,
            received_at REAL NOT NULL,interval_s REAL
        );
        CREATE TABLE IF NOT EXISTS execution_events(
            id INTEGER PRIMARY KEY,test_id INTEGER NOT NULL REFERENCES tests(id),
            event TEXT NOT NULL,occurred_at REAL NOT NULL,
            source TEXT NOT NULL DEFAULT 'dashboard'
        );
        CREATE TABLE IF NOT EXISTS current_samples(id INTEGER PRIMARY KEY,test_id INTEGER NOT NULL REFERENCES tests(id),channel TEXT NOT NULL,current_a REAL NOT NULL,recorded_at REAL NOT NULL);
        CREATE TABLE IF NOT EXISTS thermal_records(
            id INTEGER PRIMARY KEY,test_id INTEGER NOT NULL REFERENCES tests(id),
            channel TEXT NOT NULL,terminal TEXT NOT NULL DEFAULT '', current_a REAL NOT NULL DEFAULT 0,
            ambient_c REAL NOT NULL, terminal_c REAL NOT NULL, rise_c REAL NOT NULL,
            approved INTEGER NOT NULL, notes TEXT NOT NULL DEFAULT '', recorded_at REAL NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_events ON events(test_id,channel,id);
        CREATE INDEX IF NOT EXISTS idx_execution_events ON execution_events(test_id,id);
        """)
        columns={row["name"] for row in c.execute("PRAGMA table_info(tests)").fetchall()}
        if "paused_at" not in columns:
            c.execute("ALTER TABLE tests ADD COLUMN paused_at REAL")
        if "paused_seconds" not in columns:
            c.execute("ALTER TABLE tests ADD COLUMN paused_seconds REAL NOT NULL DEFAULT 0")
        additions={"operator":"TEXT NOT NULL DEFAULT ''","classification":"TEXT NOT NULL DEFAULT 'Teste'","reference_type":"TEXT NOT NULL DEFAULT ''","reference_code":"TEXT NOT NULL DEFAULT ''","rvp_code":"TEXT NOT NULL DEFAULT ''","notes":"TEXT NOT NULL DEFAULT ''","phase":"TEXT NOT NULL DEFAULT 'durability'","initial_approved":"INTEGER NOT NULL DEFAULT 0"}
        for name,definition in additions.items():
            if name not in columns:
                c.execute(f"ALTER TABLE tests ADD COLUMN {name} {definition}")
        channel_columns={row["name"] for row in c.execute("PRAGMA table_info(channel_state)").fetchall()}
        if "active" not in channel_columns:
            c.execute("ALTER TABLE channel_state ADD COLUMN active INTEGER NOT NULL DEFAULT 1")

def active(c):
    return c.execute("SELECT * FROM tests WHERE status='running' ORDER BY id DESC LIMIT 1").fetchone()

def current_test(c):
    return c.execute("SELECT * FROM tests WHERE status IN ('running','paused') ORDER BY id DESC LIMIT 1").fetchone()

def stats(c,tid,ch):
    rows=c.execute("SELECT interval_s FROM events WHERE test_id=? AND channel=? AND interval_s>0 ORDER BY id DESC LIMIT 30",(tid,ch)).fetchall()
    vals=[float(r[0]) for r in rows]
    if not vals:
        return None,None,0
    avg=statistics.mean(vals)
    sd=statistics.pstdev(vals) if len(vals)>1 else 0
    return avg,max(avg*1.5,avg+3*sd),len(vals)

def snapshot(c,t,now=None):
    now=now or time.time()
    result={}
    for ch in CHANNELS:
        s=c.execute("SELECT * FROM channel_state WHERE test_id=? AND channel=?",(t["id"],ch)).fetchone()
        avg,limit,n=stats(c,t["id"],ch)
        cycles=int(s["cycles"]) if s else 0
        since=max(0,now-s["last_event_at"]) if s and s["last_event_at"] else None
        alert=bool(t["status"]=="running" and cycles and n>=3 and limit and since is not None and since>limit and cycles<TARGET)
        result[ch]={"active":bool(s["active"]) if s else False,"cycles":cycles,"current_a":float(s["current_a"]) if s else 0,"average_interval_s":avg,"threshold_s":limit,"interval_samples":n,"seconds_since_last_cycle":since,"eta_seconds":(TARGET-cycles)*avg if avg and cycles<TARGET else (0 if cycles>=TARGET else None),"alert":alert,"complete":cycles>=TARGET}
    start=t["started_at"]
    end=t["ended_at"] or (t["paused_at"] if t["status"]=="paused" and t["paused_at"] else now)
    elapsed=max(0,end-start-float(t["paused_seconds"] or 0))
    unfinished=[v for v in result.values() if v["active"] and not v["complete"]]
    etas=[v["eta_seconds"] for v in unfinished if v["eta_seconds"] is not None]
    return {"id":t["id"],"name":t["name"],"switch_type":t["switch_type"],"product_line":t["product_line"],"operator":t["operator"],"classification":t["classification"],"reference_type":t["reference_type"],"reference_code":t["reference_code"],"rvp_code":t["rvp_code"],"notes":t["notes"],"phase":t["phase"],"initial_approved":bool(t["initial_approved"]),"status":t["status"],"started_at":datetime.fromtimestamp(start).astimezone().isoformat(timespec="seconds"),"duration_seconds":elapsed,"eta_seconds":max(etas) if unfinished and etas else (0 if not unfinished else None),"target_cycles":TARGET,"channels":result,"alerts":[ch for ch,v in result.items() if v["alert"]]}

@app.get("/")
def home():
    return render_template("dashboard.html")

@app.get("/api/state")
def state():
    with db_session() as c:
        t=current_test(c)
        return jsonify({"running":bool(t and t["status"]=="running"),"paused":bool(t and t["status"]=="paused"),"test":snapshot(c,t) if t else None})

@app.post("/api/test/start")
def start():
    p=request.get_json(silent=True) or {}
    name=str(p.get("reference_code","")).strip() or str(p.get("rvp_code","")).strip()
    typ=str(p.get("switch_type","")).strip()
    line=str(p.get("product_line","")).strip()
    operator=str(p.get("operator","")).strip()
    classification=str(p.get("classification","Teste")).strip()
    reference_type=""
    reference_code=str(p.get("reference_code","")).strip()
    rvp_code=str(p.get("rvp_code","")).strip()
    notes=str(p.get("notes","")).strip()
    selected=p.get("channels",list(CHANNELS))
    selected=[ch for ch in CHANNELS if ch in selected]
    if classification not in ("Produção","Teste"): classification="Teste"
    if not selected: return jsonify(error="Selecione pelo menos um canal para a amostra."),400
    if not all((typ,line,operator,rvp_code,reference_code)):
        return jsonify(error="Informe tipo, linha, operador, código RVP e código da referência."),400
    with LOCK,db_session() as c:
        if current_test(c):
            return jsonify(error="Já existe um ensaio em andamento ou pausado."),409
        now=time.time()
        cur=c.execute("INSERT INTO tests(name,switch_type,product_line,started_at,status,operator,classification,reference_type,reference_code,rvp_code,notes,phase,initial_approved) VALUES(?,?,?,?, 'running',?,?,?,?,?,?, 'initial',0)",(name,typ,line,now,operator,classification,reference_type,reference_code,rvp_code,notes))
        c.executemany("INSERT INTO channel_state(test_id,channel,active) VALUES(?,?,?)",[(cur.lastrowid,ch,1 if ch in selected else 0) for ch in CHANNELS])
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(cur.lastrowid,"started",now,"dashboard"))
        return jsonify(ok=True)

@app.post("/api/test/approve-initial")
def approve_initial():
    with LOCK,db_session() as c:
        t=current_test(c)
        if not t or t["status"]!="running" or t["phase"]!="initial":
            return jsonify(error="A etapa inicial não está em execução."),409
        selected=c.execute("SELECT channel,cycles FROM channel_state WHERE test_id=? AND active=1",(t["id"],)).fetchall()
        if not selected or any(int(row["cycles"])<100 for row in selected):
            return jsonify(error="Cada canal ativo precisa atingir 100 ciclos antes da aprovação."),409
        now=time.time()
        c.execute("UPDATE tests SET phase='durability',initial_approved=1 WHERE id=?",(t["id"],))
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"initial_approved",now,"dashboard"))
        return jsonify(ok=True,phase="durability",target_cycles=20000)

@app.post("/api/test/advance-thermal")
def advance_thermal():
    with LOCK,db_session() as c:
        t=current_test(c)
        if not t or t["status"]!="running" or t["phase"]!="durability":
            return jsonify(error="A durabilidade precisa estar em execução."),409
        active_channels=[r["channel"] for r in c.execute("SELECT channel FROM channel_state WHERE test_id=? AND active=1",(t["id"],)).fetchall()]
        if not active_channels or any(c.execute("SELECT cycles FROM channel_state WHERE test_id=? AND channel=?",(t["id"],ch)).fetchone()["cycles"]<20000 for ch in active_channels):
            return jsonify(error="Todos os canais ativos precisam atingir 20.000 ciclos."),409
        c.execute("UPDATE tests SET phase='thermal' WHERE id=?",(t["id"],))
        now=time.time()
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"durability_approved",now,"dashboard"))
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"thermal_started",now,"dashboard"))
        return jsonify(ok=True,phase="thermal")

@app.post("/api/test/thermal")
def thermal():
    p=request.get_json(silent=True) or {}
    try:
        channel=str(p.get("channel","")).strip()
        terminal=str(p.get("terminal","")).strip()
        amps=float(p.get("current_a",0)); ambient=float(p["ambient_c"]); terminal_c=float(p["terminal_c"])
        rise=terminal_c-ambient
    except (KeyError,TypeError,ValueError):
        return jsonify(error="Informe canal, temperatura ambiente e temperatura do terminal válidas."),400
    if channel not in CHANNELS or not all(math.isfinite(x) for x in (amps,ambient,terminal_c)) or amps<0:
        return jsonify(error="Dados térmicos inválidos."),400
    approved=rise<=45
    with LOCK,db_session() as c:
        t=current_test(c)
        if not t or t["phase"]!="thermal":
            return jsonify(error="O ensaio precisa estar na etapa térmica."),409
        c.execute("INSERT INTO thermal_records(test_id,channel,terminal,current_a,ambient_c,terminal_c,rise_c,approved,notes,recorded_at) VALUES(?,?,?,?,?,?,?,?,?,?)",(t["id"],channel,terminal,amps,ambient,terminal_c,rise,int(approved),str(p.get("notes",""))[:1000],time.time()))
    return jsonify(ok=True,approved=approved,rise_c=round(rise,2),limit_c=45)

@app.post("/api/test/pause")
def pause():
    p=request.get_json(silent=True) or {}
    source=str(p.get("source","device"))[:32]
    with LOCK,db_session() as c:
        t=active(c)
        if not t:
            return jsonify(error="Não há ensaio em andamento para pausar."),404
        now=time.time()
        c.execute("UPDATE tests SET status='paused',paused_at=? WHERE id=?",(now,t["id"]))
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"paused",now,source))
        return jsonify(ok=True,status="paused")

@app.post("/api/test/resume")
def resume():
    p=request.get_json(silent=True) or {}
    source=str(p.get("source","dashboard"))[:32]
    with LOCK,db_session() as c:
        t=current_test(c)
        if not t or t["status"]!="paused":
            return jsonify(error="Não há ensaio pausado."),404
        now=time.time()
        paused_for=now-t["paused_at"] if t["paused_at"] else 0
        c.execute("UPDATE tests SET status='running',paused_seconds=paused_seconds+?,paused_at=NULL WHERE id=?",(paused_for,t["id"]))
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"resumed",now,source))
        return jsonify(ok=True,status="running")

@app.post("/api/test/finish")
def finish():
    with LOCK,db_session() as c:
        t=current_test(c)
        if not t:
            return jsonify(error="Não há ensaio em andamento."),404
        now=time.time()
        if t["status"]=="paused" and t["paused_at"]:
            c.execute("UPDATE tests SET paused_seconds=paused_seconds+?,paused_at=NULL WHERE id=?",(now-t["paused_at"],t["id"]))
        c.execute("UPDATE tests SET status='finished',ended_at=? WHERE id=?",(now,t["id"]))
        c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"finished",now,"dashboard"))
        return jsonify(ok=True)

@app.post("/api/telemetry")
def telemetry():
    p=request.get_json(silent=True)
    if not isinstance(p,dict):
        return jsonify(error="JSON inválido."),400
    with LOCK,db_session() as c:
        t=current_test(c)
        if p.get("event")=="stop":
            if t and t["status"]=="running":
                now=time.time()
                c.execute("UPDATE tests SET status='paused',paused_at=? WHERE id=?",(now,t["id"]))
                c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"paused",now,"oled"))
            return jsonify(ok=True,paused=bool(t))
        if p.get("event")=="reset":
            if t:
                now=time.time()
                if t["status"]=="paused" and t["paused_at"]:
                    c.execute("UPDATE tests SET paused_seconds=paused_seconds+?,paused_at=NULL WHERE id=?",(now-t["paused_at"],t["id"]))
                c.execute("UPDATE tests SET status='finished',ended_at=? WHERE id=?",(now,t["id"]))
                c.execute("INSERT INTO execution_events(test_id,event,occurred_at,source) VALUES(?,?,?,?)",(t["id"],"finished",now,"arduino_reset"))
            return jsonify(ok=True,reset=True)
        cycles=p.get("cycles")
        currents=p.get("currents_a")
        if not isinstance(cycles,dict) or not isinstance(currents,dict):
            return jsonify(error="JSON precisa conter cycles e currents_a."),400
        if not t or t["status"]!="running":
            return jsonify(ok=True,ignored=True,reason="Nenhum ensaio em execução")
        now=time.time()
        for ch in CHANNELS:
            try:
                new=max(0,int(cycles[ch]))
                amps=float(currents[ch])
                if not math.isfinite(amps):
                    continue
            except (KeyError,TypeError,ValueError,OverflowError):
                continue
            old=c.execute("SELECT cycles,last_event_at FROM channel_state WHERE test_id=? AND channel=?",(t["id"],ch)).fetchone()
            last=old["last_event_at"]
            if new>old["cycles"]:
                interval=(now-last)/(new-old["cycles"]) if last else None
                c.execute("INSERT INTO events(test_id,channel,cycle_number,received_at,interval_s) VALUES(?,?,?,?,?)",(t["id"],ch,new,now,interval))
                last=now
            elif new<old["cycles"]:
                last=None
            c.execute("UPDATE channel_state SET cycles=?,current_a=?,last_event_at=? WHERE test_id=? AND channel=?",(new,amps,last,t["id"],ch))
            c.execute("INSERT INTO current_samples(test_id,channel,current_a,recorded_at) VALUES(?,?,?,?)",(t["id"],ch,amps,now))
        return jsonify(ok=True)

@app.get("/api/tests")
def history():
    with db_session() as c:
        rows=c.execute("SELECT * FROM tests ORDER BY id DESC LIMIT 100").fetchall()
        out=[]
        for t in rows:
            states=c.execute("SELECT channel,cycles,active FROM channel_state WHERE test_id=?",(t["id"],)).fetchall()
            channel_results={}
            for row in states:
                avg,limit,n=stats(c,t["id"],row["channel"])
                current_avg=c.execute("SELECT AVG(current_a) FROM current_samples WHERE test_id=? AND channel=?",(t["id"],row["channel"])).fetchone()[0]
                channel_results[row["channel"]]={"active":bool(row["active"]),"cycles":row["cycles"],"average_interval_s":avg,"average_current_a":float(current_avg) if current_avg is not None else None}
            events=[r["event"] for r in c.execute("SELECT event FROM execution_events WHERE test_id=? ORDER BY id",(t["id"],)).fetchall()]
            thermal=c.execute("SELECT channel,terminal,current_a,ambient_c,terminal_c,rise_c,approved FROM thermal_records WHERE test_id=? ORDER BY id",(t["id"],)).fetchall()
            thermal_summary=[{"channel":r["channel"],"terminal":r["terminal"],"current_a":r["current_a"],"ambient_c":r["ambient_c"],"terminal_c":r["terminal_c"],"rise_c":r["rise_c"],"approved":bool(r["approved"])} for r in thermal]
            end=t["ended_at"] or (t["paused_at"] if t["status"]=="paused" and t["paused_at"] else time.time())
            duration=max(0,end-t["started_at"]-float(t["paused_seconds"] or 0))
            out.append({"id":t["id"],"rvp_code":t["rvp_code"],"reference_code":t["reference_code"],"operator":t["operator"],"classification":t["classification"],"switch_type":t["switch_type"],"product_line":t["product_line"],"status":t["status"],"phase":t["phase"],"started_at":datetime.fromtimestamp(t["started_at"]).astimezone().isoformat(timespec="seconds"),"duration_seconds":duration,"channels":channel_results,"initial_result":"100 ciclos indutivo: "+("APROVADO" if "initial_approved" in events else "PENDENTE"),"durability_result":"20.000 ciclos resistivo: "+("APROVADO" if "durability_approved" in events else "PENDENTE"),"thermal_results":thermal_summary})
        return jsonify(out)

init()
if __name__=="__main__":
    app.run(host="0.0.0.0",port=int(os.environ.get("PORT","5000")),threaded=True)
