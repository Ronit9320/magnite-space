"""File inspection and registration through the service's dataset normalizer."""

from pathlib import Path

from .client import Client, segment
from .files import host_file
from .output import Failure


def validate_mapping(mapping):
    if mapping is None:
        return
    kind = mapping.get("kind")
    columns = set(mapping) - {"kind"}
    if not (
        (kind == "auto" and not columns)
        or (kind == "text" and columns == {"text"})
        or (kind == "messages" and columns == {"messages"})
        or (
            kind == "prompt_response"
            and columns in ({"prompt", "response"}, {"prompt", "response", "system"})
        )
    ):
        raise Failure(
            2, "invalid_mapping", "Choose prompt and response with optional system, text, or messages."
        )
    for column in columns:
        value = mapping[column]
        if not isinstance(value, str) or not value.strip() or len(value) > 200:
            raise Failure(2, "invalid_mapping", "Column names must contain 1 to 200 characters.")


class Datasets:
    def __init__(self, client: Client):
        self.client = client

    async def list(self):
        return await self.client.request("GET", "/datasets")

    async def info(self, dataset_id):
        record = await self.client.request("GET", f"/datasets/{segment(dataset_id)}")
        if not record.get("missing"):
            record["preview"] = await self.preview(dataset_id)
        return record

    async def preview(self, dataset_id, limit=3):
        if type(limit) is not int or not 1 <= limit <= 10:
            raise Failure(2, "usage", "Request between one and ten preview rows.")
        return await self.client.request("GET", f"/datasets/{segment(dataset_id)}/preview?limit={limit}")

    async def _inspect(self, path, mapping):
        validate_mapping(mapping)
        body = {"path": str(host_file(path))}
        if mapping and mapping["kind"] != "auto":
            body["mapping"] = mapping.copy()
        result = await self.client.request("POST", "/datasets/inspect", body=body)
        if result.get("error"):
            raise Failure(2, "invalid_dataset", result["error"])
        if (
            result["format"] == "text"
            and "mapping" in body
            and body["mapping"] != {"kind": "text", "text": "text"}
        ):
            raise Failure(2, "invalid_mapping", "Plain text supports only --text-column text.")
        if result["needs_mapping"] and "mapping" not in body:
            columns = ", ".join(result["columns"])
            raise Failure(2, "mapping_required", f"Choose a column mapping. Available columns: {columns}")
        if not result["samples"]:
            raise Failure(
                2, "empty_dataset", f"No usable samples in preview. Skipped {result['skipped']} rows."
            )
        return body, result

    async def inspect(self, path: Path, mapping=None):
        _, preview = await self._inspect(path, mapping)
        return preview

    async def ingest(self, path: Path, mapping=None):
        body, _ = await self._inspect(path, mapping)
        return await self.client.request("POST", "/datasets/ingest", body=body)

    async def remove(self, dataset_id):
        await self.client.request("DELETE", f"/datasets/{segment(dataset_id)}")
        return {"id": dataset_id, "status": "removed"}
