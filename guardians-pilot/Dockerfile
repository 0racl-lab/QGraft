# QGraft inference-check sidecar for the Network Guardians pilot.
# Runs next to a Lite node; answers inference checks (Host mode) and data-prep
# jobs (Prep mode) on port 8471.
FROM python:3.12-slim

RUN pip install --no-cache-dir numpy==2.1.3 \
 && useradd --create-home --uid 10001 qgraft

WORKDIR /app
COPY qgraft_infer.py qgraft_prep.py determinism_test.py harness.py ./
COPY model/ ./model/
COPY sidecar/ ./sidecar/
COPY monitor/ ./monitor/

# Refuse to start if the model is not the published one.
ENV QGRAFT_PORT=8471 \
    QGRAFT_MODES=host,prep \
    QGRAFT_EXPECTED_MODEL_ID=f4f053461466ac13f7f05200a7dc8f777db7473fd50f5ee45b0b6e4a0e12e698 \
    PYTHONUNBUFFERED=1

USER qgraft
EXPOSE 8471
HEALTHCHECK --interval=30s --timeout=3s --retries=3 \
  CMD python -c "import urllib.request,sys; sys.exit(0 if urllib.request.urlopen('http://127.0.0.1:8471/health',timeout=2).status==200 else 1)"
CMD ["python", "sidecar/server.py"]
