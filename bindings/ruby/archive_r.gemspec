require 'fileutils'

binding_root = __dir__
project_root = File.expand_path('../..', binding_root)
license_source = File.join(project_root, 'LICENSE')
license_target = File.join(binding_root, 'LICENSE')
notice_source = File.join(project_root, 'NOTICE')
notice_target = File.join(binding_root, 'NOTICE')
version_source = File.join(project_root, 'VERSION')
version_target = File.join(binding_root, 'VERSION')

if File.exist?(license_source)
  # Ensure the gem bundles the root LICENSE verbatim to keep notices in sync
  unless File.exist?(license_target) && FileUtils.identical?(license_source, license_target)
    FileUtils.cp(license_source, license_target)
  end
else
  warn "[archive_r] WARNING: LICENSE not found at #{license_source}"
end

if File.exist?(notice_source)
  # Ensure the gem bundles the root NOTICE verbatim to keep notices in sync
  unless File.exist?(notice_target) && FileUtils.identical?(notice_source, notice_target)
    FileUtils.cp(notice_source, notice_target)
  end
else
  warn "[archive_r] WARNING: NOTICE not found at #{notice_source}"
end

if File.exist?(version_source)
  # Ensure the gem bundles the root VERSION verbatim to keep version metadata in sync
  unless File.exist?(version_target) && FileUtils.identical?(version_source, version_target)
    FileUtils.cp(version_source, version_target)
  end
else
  warn "[archive_r] WARNING: VERSION not found at #{version_source}"
end

Gem::Specification.new do |spec|
  spec.name          = "archive_r_ruby"
  spec.version       = File.read(version_source).strip
  spec.authors       = ["raizo.tcs"]
  spec.email         = ["raizo.tcs@users.noreply.github.com"]
  
  spec.summary       = "Recursive archive traversal for Ruby with streaming by default and optional seekable nested reads"
  spec.description   = "Traverse nested and split archives with libarchive. Stream by default or opt into temporary files, replay or bounded history for seekable child input."
  spec.homepage      = "https://github.com/raizo-tcs/archive_r"
  spec.license       = "MIT"
  
  spec.required_ruby_version = ">= 2.7.0"
  
  spec.files         = Dir["lib/**/*", "ext/**/*", "README.md", "LICENSE", "NOTICE", "VERSION"]
  spec.require_paths = ["lib"]
  spec.extensions    = ["ext/archive_r/extconf.rb"]
  
  spec.metadata["homepage_uri"] = spec.homepage
  spec.metadata["source_code_uri"] = spec.homepage
  spec.metadata["bug_tracker_uri"] = "https://github.com/raizo-tcs/archive_r/issues"
  spec.metadata["changelog_uri"] = "https://github.com/raizo-tcs/archive_r/releases"
  
  spec.add_development_dependency "rake", "~> 13.4"
  spec.add_development_dependency "minitest", "~> 5.0"
end
