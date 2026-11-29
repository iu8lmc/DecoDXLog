"""DecoDXLog Cloud — i documenti: profili stazione e impostazioni.

Il log di una stazione non e' solo l'elenco dei QSO. Qui si controlla che
profili e impostazioni viaggino con le stesse regole, sullo stesso cursore.
"""

from __future__ import annotations

import os
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor

import pytest

os.environ.setdefault("DECOLOG_DATABASE_URL", "sqlite:///" + os.path.join(tempfile.mkdtemp(), "d.sqlite"))

from fastapi.testclient import TestClient  # noqa: E402

from decolog_cloud import models, sync  # noqa: E402
from decolog_cloud.main import app  # noqa: E402

from .helpers import approve  # noqa: E402


@pytest.fixture()
def client(tmp_path):
    url = "sqlite:///" + str(tmp_path / "cloud.sqlite").replace("\\", "/")
    engine = models.create_engine(url, future=True, connect_args={"check_same_thread": False})
    models.engine = engine
    models.SessionLocal.configure(bind=engine)
    models.Base.metadata.create_all(engine)
    with TestClient(app) as c:
        yield c


def account(client, callsign="IU8LMC"):
    reply = client.post("/v1/auth/signup", json={"callsign": callsign, "password": "una password lunga"})
    approve(client, callsign)
    return {"Authorization": "Bearer " + reply.json()["token"]}


def profile(key="p1", revision=1, name="Casa", **extra):
    return {
        "kind": "profile",
        "key": key,
        "revision": revision,
        "data": {"name": name, "stationCallsign": "IU8LMC", "myGridsquare": "JN70", **extra},
    }


def test_campaign_precondition_replay_and_concurrent_writers(client):
    assert "campaign-cas-v1" in client.get("/v1/health").json()["features"]
    headers = account(client)
    def campaign(revision, base, title):
        return {"kind": "campaign", "key": "expedition", "revision": revision,
                "baseRevision": base, "data": {"id": "expedition", "revision": revision, "title": title}}
    initial = campaign(3, 0, "Original")  # local history can predate first upload
    send = lambda item: client.post("/v1/sync/push", json={"docs": [item]}, headers=headers).json()["docResults"][0]
    first = send(initial)
    assert first["status"] == "applied"
    assert send(initial)["seq"] == first["seq"]
    assert send({**initial, "baseRevision": None})["status"] == "rejected"
    assert send(campaign(4, 0, "Stale"))["status"] == "stale"
    with models.SessionLocal() as db:
        account_id = db.query(models.Account.id).filter_by(callsign="IU8LMC").one()[0]
    barrier = threading.Barrier(2)
    def worker(title):
        with models.SessionLocal() as db:
            acct = db.get(models.Account, account_id)
            barrier.wait(timeout=5)
            result = sync.apply_doc(db, acct, campaign(4, 3, title), title)
            db.commit()
            return result
    with ThreadPoolExecutor(max_workers=2) as pool:
        results = list(pool.map(worker, ("Alpha", "Bravo")))
    assert sorted(result["status"] for result in results) == ["applied", "stale"]
    stored = client.get("/v1/sync/pull", headers=headers).json()["docs"][0]
    assert stored["data"]["title"] in {"Alpha", "Bravo"} and stored["revision"] == 4
    assert send({**campaign(5, 4, "Bad"), "deleted": True})["status"] == "rejected"
    assert send({**campaign(5, 4, "Bad"), "data": {"id": "other", "revision": 5}})["status"] == "rejected"


def test_a_profile_travels_like_a_qso(client):
    headers = account(client)
    reply = client.post("/v1/sync/push", json={"docs": [profile()]}, headers=headers)
    assert reply.status_code == 200
    assert reply.json()["docResults"][0]["status"] == "applied"

    pulled = client.get("/v1/sync/pull", headers=headers).json()
    assert pulled["qsos"] == []
    assert len(pulled["docs"]) == 1
    assert pulled["docs"][0]["kind"] == "profile"
    assert pulled["docs"][0]["data"]["myGridsquare"] == "JN70"


def test_qsos_and_documents_share_one_cursor(client):
    headers = account(client)
    client.post(
        "/v1/sync/push",
        json={
            "qsos": [{"uuid": "u1", "call": "DL9ZZT", "band": "20m", "mode": "CW",
                      "startedAt": "2026-09-18T07:00:00Z", "fields": {"CALL": "DL9ZZT"}}],
            "docs": [profile()],
        },
        headers=headers,
    )
    first = client.get("/v1/sync/pull", headers=headers).json()
    assert len(first["qsos"]) == 1 and len(first["docs"]) == 1

    # Dal cursore in poi non torna niente: un secondo dispositivo non riscarica
    # il mondo a ogni giro.
    again = client.get("/v1/sync/pull", params={"since": first["cursor"]}, headers=headers).json()
    assert again["qsos"] == [] and again["docs"] == []


def test_an_older_revision_does_not_win(client):
    headers = account(client)
    client.post("/v1/sync/push", json={"docs": [profile(revision=4, name="Nuovo")]}, headers=headers)
    reply = client.post("/v1/sync/push", json={"docs": [profile(revision=2, name="Vecchio")]}, headers=headers)
    assert reply.json()["docResults"][0]["status"] == "stale"

    pulled = client.get("/v1/sync/pull", headers=headers).json()
    assert pulled["docs"][0]["data"]["name"] == "Nuovo"


def test_a_conflict_keeps_the_loser(client):
    headers = account(client)
    client.post("/v1/sync/push", json={"docs": [profile(revision=1, name="Da casa")]}, headers=headers)
    reply = client.post("/v1/sync/push", json={"docs": [profile(revision=1, name="Dal portatile")]},
                        headers=headers)
    result = reply.json()["docResults"][0]
    assert result["status"] == "conflict"
    assert result["revision"] == 2

    pulled = client.get("/v1/sync/pull", headers=headers).json()
    assert pulled["docs"][0]["data"]["name"] == "Dal portatile"
    with models.SessionLocal() as db:
        kept = db.query(models.DocHistory).all()
        assert len(kept) == 1 and kept[0].data["name"] == "Da casa"


def test_settings_are_one_document(client):
    headers = account(client)
    values = {"ui/language": "it", "theme/name": "ocean", "awards/band": "20m"}
    client.post("/v1/sync/push",
                json={"docs": [{"kind": "setting", "key": "station", "revision": 1, "data": values}]},
                headers=headers)

    pulled = client.get("/v1/sync/pull", headers=headers).json()
    assert pulled["docs"][0]["key"] == "station"
    assert pulled["docs"][0]["data"]["theme/name"] == "ocean"


def test_a_deleted_profile_travels_too(client):
    headers = account(client)
    client.post("/v1/sync/push", json={"docs": [profile()]}, headers=headers)
    gone = dict(profile(revision=2), deleted=True)
    client.post("/v1/sync/push", json={"docs": [gone]}, headers=headers)

    pulled = client.get("/v1/sync/pull", headers=headers).json()
    assert pulled["docs"][0]["deleted"] is True


def test_documents_stay_inside_the_account(client):
    mine = account(client, "IU8LMC")
    yours = account(client, "DL9ZZT")
    client.post("/v1/sync/push", json={"docs": [profile()]}, headers=mine)
    assert client.get("/v1/sync/pull", headers=yours).json()["docs"] == []


def test_a_document_without_a_name_is_refused(client):
    headers = account(client)
    reply = client.post("/v1/sync/push",
                        json={"docs": [{"kind": "", "key": "", "revision": 1, "data": {}}]},
                        headers=headers)
    assert reply.json()["docResults"][0]["status"] == "rejected"
