FROM python:3.12-slim

ENV PYTHONDONTWRITEBYTECODE=1 \
    PYTHONUNBUFFERED=1 \
    PORT=8080

WORKDIR /app
COPY pyproject.toml README.md ./
COPY aura_backend ./aura_backend
RUN pip install --no-cache-dir .

USER 65532:65532
CMD ["sh", "-c", "uvicorn aura_backend.main:app --host 0.0.0.0 --port ${PORT}"]
