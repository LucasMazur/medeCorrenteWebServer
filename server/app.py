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
    c=sqlite3.connect(DB,timeout=10); c.row_factory=sqlite3.Row
    c.execute("PRAGMA foreign_keys=ON"); return c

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
        CREATE TABLE IF NOT EXISTS tests(id INTEGER PRIMARY KEY,name TEXT NOT NULL,switch_type TEXT NOT NULL,product_line TEXT NOT NULL,started_at REAL NOT NULL,ended_at REAL,status TEXT NOT NULL DEFAULT 'running');
        CREATE TABLE IF NOT EXISTS channel_state(test_id INTEGER NOT NULL REFERENCES tests(id),channel TEXT NOT NULL,cycles INTEGER NOT NULL DEFAULT 0,current_a REAL NOT NULL DEFAULT 0,last_event_at REAL,PRIMARY KEY(test_id,channel));
        CREATE TABLE IF NOT EXISTS events(id INTEGER PRIMARY KEY,test_id INTEGER NOT NULL REFERENCES tests(id),channel TEXT NOT NULL,cycle_number INTEGER NOT NULL,received_at REAL NOT NULL,interval_s REAL);
        CREATE INDEX IF NOT EXISTS idx_events ON events(test_id,channel,id);
        """)

def active(c):
    return c.execute("SELECT * FROM tests WHERE status='running' ORDER BY id DESC LIMIT 1").fetchone()

def stats(c,tid,ch):
    rows=c.execute("SELECT interval_s FROM events WHERE test_id=? AND channel=? AND interval_s>0 ORDER BY id DESC LIMIT 30",(tid,ch)).fetchall()
    vals=[float(r[0]) for r in rows]
    if not vals:return None,None,0
    avg=statistics.mean(vals); sd=statistics.pstdev(vals) if len(vals)>1 else 0
    return avg,max(avg*1.5,avg+3*sd),len(vals)

def snapshot(c,t,now=None):
    now=now or time.time(); result={}
    for ch in CHANNELS:
        s=c.execute("SELECT * FROM channel_state WHERE test_id=? AND channel=?",(t["id"],ch)).fetchone()
        avg,limit,n=stats(c,t["id"],ch)
        cycles=int(s["cycles"]) if s else 0
        since=max(0,now-s["last_event_at"]) if s and s["last_event_at"] else None
        alert=bool(cycles and n>=3 and limit and since is not None and since>limit and cycles<TARGET)
        result[ch]={"cycles":cycles,"current_a":float(s["current_a"]) if s else 0,"average_interval_s":avg,"threshold_s":limit,"interval_samples":n,"seconds_since_last_cycle":since,"eta_seconds":(TARGET-cycles)*avg if avg and cycles<TARGET else (0 if cycles>=TARGET else None),"alert":alert,"complete":cycles>=TARGET}
    start=t["started_at"]; end=t["ended_at"] or now
    unfinished=[v for v in result.values() if not v["complete"]]
    etas=[v["eta_seconds"] for v in unfinished if v["eta_seconds"] is not None]
    return {"id":t["id"],"name":t["name"],"switch_type":t["switch_type"],"product_line":t["product_line"],"status":t["status"],"started_at":datetime.fromtimestamp(start).astimezone().isoformat(timespec="seconds"),"duration_seconds":max(0,end-start),"eta_seconds":max(etas) if unfinished and etas else (0 if not unfinished else None),"target_cycles":TARGET,"channels":result,"alerts":[ch for ch,v in result.items() if v["alert"]]}

@app.get("/")
def home(): return render_template("dashboard.html")

@app.get("/api/state")
def state():
    with db_session() as c:
        t=active(c)
        return jsonify({"running":bool(t),"test":snapshot(c,t) if t else None})

@app.post("/api/test/start")
def start():
    p=request.get_json(silent=True) or {}
    name=str(p.get("name","")).strip(); typ=str(p.get("switch_type","")).strip(); line=str(p.get("product_line","")).strip()
    if not all((name,typ,line)):return jsonify(error="Informe nome do ensaio, tipo de interruptor e linha."),400
    with LOCK,connect() as c:
        if active(c):return jsonify(error="Já existe um ensaio em andamento."),409
        cur=c.execute("INSERT INTO tests(name,switch_type,product_line,started_at,status) VALUES(?,?,?,?, 'running')",(name,typ,line,time.time()))
        c.executemany("INSERT INTO channel_state(test_id,channel) VALUES(?,?)",[(cur.lastrowid,ch) for ch in CHANNELS])
        return jsonify(ok=True)

@app.post("/api/test/finish")
def finish():
    with LOCK,connect() as c:
        t=active(c)
        if not t:return jsonify(error="Não há ensaio em andamento."),404
        c.execute("UPDATE tests SET status='finished',ended_at=? WHERE id=?",(time.time(),t["id"]))
        return jsonify(ok=True)

@app.post("/api/telemetry")
def telemetry():
    p=request.get_json(silent=True)
    if not isinstance(p,dict):return jsonify(error="JSON inválido."),400
    with LOCK,connect() as c:
        t=active(c)
        if p.get("event")=="reset":
            if t:c.execute("UPDATE tests SET status='finished',ended_at=? WHERE id=?",(time.time(),t["id"]))
            return jsonify(ok=True,reset=True)
        cycles=p.get("cycles"); currents=p.get("currents_a")
        if not isinstance(cycles,dict) or not isinstance(currents,dict):return jsonify(error="JSON precisa conter cycles e currents_a."),400
        if not t:return jsonify(ok=True,ignored=True,reason="Nenhum ensaio ativo")
        now=time.time()
        for ch in CHANNELS:
            try:
                new=max(0,int(cycles[ch])); amps=float(currents[ch])
                if not math.isfinite(amps):continue
            except (KeyError,TypeError,ValueError,OverflowError):continue
            old=c.execute("SELECT cycles,last_event_at FROM channel_state WHERE test_id=? AND channel=?",(t["id"],ch)).fetchone()
            last=old["last_event_at"]
            if new>old["cycles"]:
                interval=(now-last)/(new-old["cycles"]) if last else None
                c.execute("INSERT INTO events(test_id,channel,cycle_number,received_at,interval_s) VALUES(?,?,?,?,?)",(t["id"],ch,new,now,interval)); last=now
            elif new<old["cycles"]:last=None
            c.execute("UPDATE channel_state SET cycles=?,current_a=?,last_event_at=? WHERE test_id=? AND channel=?",(new,amps,last,t["id"],ch))
        return jsonify(ok=True)

@app.get("/api/tests")
def history():
    with db_session() as c:
        rows=c.execute("SELECT * FROM tests ORDER BY id DESC LIMIT 100").fetchall(); out=[]
        for t in rows:
            states=c.execute("SELECT channel,cycles FROM channel_state WHERE test_id=?",(t["id"],)).fetchall()
            channel_results={}
            for row in states:
                avg,limit,n=stats(c,t["id"],row["channel"])
                channel_results[row["channel"]]={"cycles":row["cycles"],"average_interval_s":avg}
            out.append({"id":t["id"],"name":t["name"],"switch_type":t["switch_type"],"product_line":t["product_line"],"status":t["status"],"started_at":datetime.fromtimestamp(t["started_at"]).astimezone().isoformat(timespec="seconds"),"duration_seconds":(t["ended_at"] or time.time())-t["started_at"],"channels":channel_results})
        return jsonify(out)

init()
if __name__=="__main__":app.run(host="0.0.0.0",port=int(os.environ.get("PORT","5000")),threaded=True)
