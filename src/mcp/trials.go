package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
)

// Aperture's first 256 bins are the combined histogram (mono or RGB).
// Send 32 sums and the end bins to keep long comparisons economical.
func summarizePreview(meta object) {
	bins := list(meta["bins"])
	delete(meta, "bins")
	if len(bins) < 256 {
		return
	}
	hist := [32]int64{}
	for i, x := range bins[:256] {
		count, _ := x.(json.Number)
		n, _ := count.Int64()
		hist[i/8] += n
	}
	meta["histogram"] = hist
	meta["firstBin"] = bins[0]
	meta["lastBin"] = bins[255]
}

func (s *session) preview(ctx context.Context, base, p snapshot, args, extra object) (object, error) {
	req := subset(args, "id", "lane", "stf", "region")
	req["action"] = "preview"
	data := object{"revision": base.revision}
	if args["region"] != nil {
		data["region"] = args["region"]
	}
	for k, v := range extra {
		data[k] = v
	}
	if key := str(args, "draft"); key != "" {
		data["draft"] = key
	}
	blocks := []object{}
	var before output
	if id := number(args, "compareTo", 0); id != 0 {
		original := subset(req, "action", "stf", "region")
		original["id"] = id
		prev, err := s.job(ctx, base.raw, original)
		if err != nil {
			return nil, fmt.Errorf("original: %w", err)
		}
		summarizePreview(prev.data)
		prev.data["id"] = id
		before = prev
		data["before"] = prev.data
		blocks = append(blocks, textBlock(fmt.Sprintf("Before · #%d", id)), prev.picture)
		req["scale"] = prev.data["scale"]
	}
	after, err := s.job(ctx, p.raw, req)
	if err != nil {
		return nil, err
	}
	summarizePreview(after.data)
	id := number(args, "id", p.selected())
	after.data["id"] = id
	data["preview"] = after.data
	if len(blocks) > 0 {
		blocks = append(blocks, textBlock(fmt.Sprintf("After · #%d · same scale", id)))
	}
	// Show the exact two preview buffers used by the client. The live editor
	// does no image processing and retains no copy of the trial project.
	if extra["draft"] != nil && flagValue(base.view, "livePreview") {
		review := object{"width": after.data["width"], "height": after.data["height"], "nodeCount": len(list(p.graph["nodes"]))}
		if before.pixels != nil {
			review["beforeWidth"] = before.data["width"]
			review["beforeHeight"] = before.data["height"]
			review["original"] = before.pixels
		}
		if _, _, err := s.remote(ctx, "trial", base.revision, after.pixels, review); err != nil {
			return nil, err
		}
		data["shownInEditor"] = true
	}
	return resultData(data, append(blocks, after.picture)...), nil
}

func (s *session) edit(ctx context.Context, base, p snapshot, args, extra object) (object, error) {
	steps, err := prepareSteps(list(args["steps"]))
	if err != nil {
		return nil, err
	}
	trial := flagValue(args, "trial")
	if !trial && (args["compareTo"] != nil || args["draft"] != nil) {
		return nil, errors.New("compareTo and draft require trial=true. Use aperture_commit for a reviewed draft")
	}
	out, err := s.job(ctx, p.raw, object{"action": "edit", "edits": steps})
	if err != nil {
		return nil, err
	}
	if !trial {
		return s.change(ctx, base, "edit", out.raw, nil)
	}
	candidate, err := parseSnapshot(base.revision, out.raw, nil)
	if err != nil {
		return nil, err
	}
	id, err := token()
	if err != nil {
		return nil, err
	}
	data := candidate.summary()
	for k, v := range extra {
		data[k] = v
	}
	data["draft"] = id
	data["applied"] = false
	data["steps"] = args["steps"]
	// A trial must actually render successfully before becoming committable.
	result, err := s.preview(ctx, base, candidate, subset(args, "compareTo"), data)
	if err != nil {
		return nil, fmt.Errorf("trial not applied: %w", err)
	}
	if !flagValue(result, "isError") {
		if len(s.drafts) == 3 {
			copy(s.drafts, s.drafts[1:])
			s.drafts = s.drafts[:2]
		}
		s.drafts = append(s.drafts, draft{id, candidate})
	}
	return result, nil
}

// The Teyra engine chooses levels and builds an editable, named sequence from
// measured samples. Show the actual public steps so clients can refine them.
func (s *session) improve(ctx context.Context, p snapshot, args object) (object, error) {
	req := subset(args, "id", "style")
	req["action"] = "suggest"
	suggestion, err := s.job(ctx, p.raw, req)
	if err != nil {
		return nil, err
	}
	data := suggestion.data
	steps := []any{}
	for _, raw := range list(data["steps"]) {
		it := props(raw)
		step := subset(it, "op", "kind", "alias", "name", "id", "ids")
		if origin := str(it, "source"); origin != "" {
			step["from"] = origin
		}
		if links := list(it["links"]); len(links) > 0 {
			inputs := object{}
			for _, x := range links {
				link := props(x)
				inputs[str(link, "port")] = link["source"]
			}
			step["inputs"] = inputs
		}
		if settings := props(it["settings"]); settings != nil {
			step["settings"] = subset(settings, "value", "radius", "tones")
		}
		if err := validate(step, editSchema(), "suggestion"); err != nil {
			return nil, err
		}
		steps = append(steps, step)
	}
	return s.edit(ctx, p, p, object{"steps": steps, "compareTo": data["id"], "trial": true}, subset(data, "style", "samples", "notes"))
}
